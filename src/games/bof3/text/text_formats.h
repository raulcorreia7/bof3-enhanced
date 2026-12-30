#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace bof3
{

struct PrintfSpecifier
{
    std::string token;
    std::string flags;
    std::string width;
    std::string precision;
    std::string length;
    char conversion = '\0';

    [[nodiscard]] bool operator==(const PrintfSpecifier& other) const noexcept = default;
};

// Extracts C printf conversion specifiers (e.g. %d, %2d, %3d/%3d, %-8s, %04X),
// skipping {CONTROL} markers, escaped %%, and natural-language percents such as "100% HP".
[[nodiscard]] std::vector<PrintfSpecifier> ExtractPrintfSpecifiers(std::string_view text);

// Verifies that original and translated text carry identical ordered printf conversion specifiers.
[[nodiscard]] bool SamePrintfSpecifiers(std::string_view original, std::string_view translated);

[[nodiscard]] std::string FormatPrintfSpecifiers(std::string_view text);

} // namespace bof3
