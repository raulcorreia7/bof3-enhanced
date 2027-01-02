#pragma once

#include "games/bof3/text/text_formats.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bof3
{
enum class TextForm
{
    Dialogue,
    Resource,
    Name,
    Credits,
    SaveTitle
};

struct TextRun
{
    std::size_t offset;
    std::size_t length;
    std::string_view text;
};

[[nodiscard]] std::optional<std::vector<TextRun>>
TranslateRuns(TextForm form, std::span<const std::uint8_t> bytes, std::string_view translation);

[[nodiscard]] std::string_view NativeGlyphMark(std::uint8_t code) noexcept;
[[nodiscard]] std::optional<std::string> DecodeText(TextForm form,
                                                    std::span<const std::uint8_t> bytes);
[[nodiscard]] bool SameTextControls(std::string_view original, std::string_view translated);
[[nodiscard]] bool HasBalancedControls(std::string_view text);
[[nodiscard]] std::string FormatControlMarkers(std::string_view text);
}
