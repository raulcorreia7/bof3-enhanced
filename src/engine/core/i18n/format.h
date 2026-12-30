#pragma once

#include "engine/core/i18n/locale_id.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace core::i18n
{

struct FormatArg
{
    enum class Kind : std::uint8_t
    {
        String,
        Int,
    };

    std::string_view name;
    Kind kind = Kind::String;
    std::string_view string_value;
    std::int64_t int_value = 0;

    [[nodiscard]] static constexpr FormatArg String(std::string_view arg_name,
                                                    std::string_view value) noexcept
    {
        return FormatArg{
            .name = arg_name,
            .kind = Kind::String,
            .string_value = value,
            .int_value = 0,
        };
    }

    [[nodiscard]] static constexpr FormatArg Int(std::string_view arg_name,
                                                 std::int64_t value) noexcept
    {
        return FormatArg{
            .name = arg_name,
            .kind = Kind::Int,
            .string_value = {},
            .int_value = value,
        };
    }
};

struct FormatResult
{
    std::string text;
    bool ok = false;
};

// Formats `${name}` placeholders and `${count, plural, one {...} other {...}}` blocks with `#`
// count substitution and `\${` / `\#` escaping, preserving single-brace `{...}` tokens verbatim.
[[nodiscard]] FormatResult FormatMessage(std::string_view pattern, const LocaleId& locale,
                                         std::span<const FormatArg> args);
[[nodiscard]] FormatResult FormatMessage(std::string_view pattern, std::string_view locale_tag,
                                         std::span<const FormatArg> args);
[[nodiscard]] bool ValidateMessagePattern(std::string_view pattern) noexcept;

} // namespace core::i18n
