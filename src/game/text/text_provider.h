#pragma once

#include "game/text/text_inventory.h"
#include "game/text/text_table.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace game
{
struct TextCluster
{
    std::size_t bytes;
    int advance;
    bool break_before;
};

class TextLocale
{
public:
    virtual ~TextLocale() = default;
    [[nodiscard]] virtual std::string_view Lookup(TextKey key) const = 0;
    [[nodiscard]] virtual TextCluster MeasureNext(std::string_view text) const = 0;
};

struct TextCell
{
    std::string text;
    int advance = 0;
    int word_width = 0;

    [[nodiscard]] bool Wrap(int x, int left, int right) const noexcept;
};

class TextReplacement
{
public:
    [[nodiscard]] static std::optional<TextReplacement>
    Prepare(const DiscTextTable& table, std::size_t slot, std::span<const std::uint8_t> archive,
            const TextLocale& locale);

    [[nodiscard]] const TextCell* At(std::size_t source_offset) const noexcept;

private:
    std::vector<std::optional<TextCell>> m_cells;
};
}
