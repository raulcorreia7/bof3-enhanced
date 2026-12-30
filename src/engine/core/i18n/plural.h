#pragma once

#include "engine/core/i18n/locale_id.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace core::i18n
{

enum class PluralCategory : std::uint8_t
{
    Zero,
    One,
    Few,
    Many,
    Other,
};

[[nodiscard]] std::string_view PluralCategoryName(PluralCategory category) noexcept;
[[nodiscard]] std::optional<PluralCategory> ParsePluralCategory(std::string_view name) noexcept;

// Pure CLDR cardinal plural selection for integer counts without external ICU dependencies.
// Covers en, de, fr, pt, es, it, ru, pl, ja, zh, ko; unsupported locales fall back to one/other.
[[nodiscard]] PluralCategory SelectPluralCategory(const LocaleId& locale,
                                                  std::int64_t count) noexcept;
[[nodiscard]] PluralCategory SelectPluralCategory(std::string_view locale_tag,
                                                  std::int64_t count) noexcept;

} // namespace core::i18n
