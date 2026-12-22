#pragma once

#include "game/text/text_inventory.h"
#include "game/text/text_table.h"

#include "runtime/text_output.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bof3
{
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
            const runtime::TextOutput& output);

    [[nodiscard]] const TextCell* At(std::size_t source_offset) const noexcept;

private:
    std::vector<std::optional<TextCell>> m_cells;
};
}
