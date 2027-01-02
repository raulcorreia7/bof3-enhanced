#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace runtime
{
struct TextOutputApi;
} // namespace runtime

namespace bof3
{
struct DiscTextTable;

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
            const runtime::TextOutputApi& output);

    [[nodiscard]] const TextCell* At(std::size_t source_offset) const noexcept;

private:
    std::vector<std::optional<TextCell>> m_cells;
};
}
