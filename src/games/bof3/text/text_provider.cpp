#include "games/bof3/text/text_provider.h"

#include "games/bof3/text/text_aliases.h"
#include "games/bof3/text/text_codec.h"
#include "games/bof3/text/text_inventory.h"
#include "games/bof3/text/text_table.h"
#include "sdk/runtime/text_output.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace bof3
{
namespace
{
bool SetCells(std::span<std::optional<TextCell>> cells, std::string_view text,
              const runtime::TextOutput& output)
{
    std::vector<runtime::TextCluster> clusters;
    int width = 0;
    for (auto rest = text; !rest.empty();)
    {
        const auto cluster = output.MeasureNext(rest);
        if (cluster.bytes == 0 || cluster.bytes > rest.size() || cluster.advance < 0 ||
            cluster.advance > std::numeric_limits<int>::max() - width)
        {
            return false;
        }
        width += cluster.advance;
        clusters.push_back(cluster);
        rest.remove_prefix(cluster.bytes);
    }
    std::size_t index = 0;
    std::size_t remainder = cells.empty() ? 0 : cells.size() - 1;
    TextCell* word = nullptr;
    for (auto& target : cells)
    {
        auto& cell = target.emplace();
        remainder += clusters.size();
        const auto count = remainder / cells.size();
        remainder %= cells.size();
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& cluster = clusters[index++];
            const std::string_view slice = text.substr(0, cluster.bytes);
            if (word == nullptr || (i == 0 && cluster.break_before))
            {
                word = &cell;
                word->word_width = cell.advance;
            }
            cell.text.append(slice);
            text.remove_prefix(cluster.bytes);
            cell.advance += cluster.advance;
            word->word_width += cluster.advance;
            if (i + 1U == count && cluster.break_before && slice == " ")
            {
                word = nullptr;
            }
        }
    }
    return true;
}
}

bool TextCell::Wrap(int x, int left, int right) const noexcept
{
    if (x <= left || right <= left || advance == 0)
    {
        return false;
    }
    const auto available = static_cast<std::int64_t>(right) - left;
    const auto required = word_width > available ? advance : std::max(word_width, advance);
    return static_cast<std::int64_t>(x) + required > right;
}

namespace
{
std::string_view LookupWithAliases(const DiscTextTable& table, std::size_t slot,
                                   const runtime::TextOutput& output)
{
    auto lookup = [&output](TextKey key)
    { return output.Lookup(std::format("{}.{}", key.table, key.slot)); };
    if (const std::string_view direct = ResolveText(table.slots, {table.id, slot}, lookup);
        !direct.empty())
    {
        return direct;
    }
    for (const auto& alias : SemanticTableAliases(table.id))
    {
        if (const std::string_view aliased = ResolveText(table.slots, {alias, slot}, lookup);
            !aliased.empty())
        {
            return aliased;
        }
    }
    return {};
}
} // namespace

std::optional<TextReplacement> TextReplacement::Prepare(const DiscTextTable& table,
                                                        std::size_t slot,
                                                        std::span<const std::uint8_t> archive,
                                                        const runtime::TextOutput& output)
{
    const std::string_view translation = LookupWithAliases(table, slot, output);
    if (translation.empty())
    {
        return std::nullopt;
    }
    const auto& source = table.slots[slot];
    if (source.offset > archive.size() || source.length > archive.size() - source.offset)
    {
        return std::nullopt;
    }
    const auto runs =
        TranslateRuns(table.form, archive.subspan(source.offset, source.length), translation);
    if (!runs)
    {
        return std::nullopt;
    }
    TextReplacement result;
    result.m_cells.resize(source.length);
    for (const auto& run : *runs)
    {
        if (!SetCells(std::span{result.m_cells}.subspan(run.offset, run.length), run.text, output))
        {
            return std::nullopt;
        }
    }
    return result;
}

const TextCell* TextReplacement::At(std::size_t source_offset) const noexcept
{
    if (source_offset >= m_cells.size())
    {
        return nullptr;
    }
    const auto& cell = m_cells[source_offset];
    return cell.has_value() ? &cell.value() : nullptr;
}
}
