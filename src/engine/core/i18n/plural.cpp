#include "engine/core/i18n/plural.h"

#include "engine/core/i18n/locale_id.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace core::i18n
{
namespace
{

std::uint64_t AbsCount(std::int64_t count) noexcept
{
    if (count < 0)
    {
        return 0ULL - static_cast<std::uint64_t>(count);
    }
    return static_cast<std::uint64_t>(count);
}

} // namespace

std::string_view PluralCategoryName(PluralCategory category) noexcept
{
    switch (category)
    {
    case PluralCategory::Zero:
        return "zero";
    case PluralCategory::One:
        return "one";
    case PluralCategory::Few:
        return "few";
    case PluralCategory::Many:
        return "many";
    case PluralCategory::Other:
        return "other";
    }
    return "other";
}

std::optional<PluralCategory> ParsePluralCategory(std::string_view name) noexcept
{
    if (name == "zero")
    {
        return PluralCategory::Zero;
    }
    if (name == "one")
    {
        return PluralCategory::One;
    }
    if (name == "few")
    {
        return PluralCategory::Few;
    }
    if (name == "many")
    {
        return PluralCategory::Many;
    }
    if (name == "other")
    {
        return PluralCategory::Other;
    }
    return std::nullopt;
}

PluralCategory SelectPluralCategory(const LocaleId& locale, std::int64_t count) noexcept
{
    const std::uint64_t n = AbsCount(count);
    const std::string_view lang = locale.language;

    if (lang == "ja" || lang == "zh" || lang == "ko")
    {
        return PluralCategory::Other;
    }

    if (lang == "fr" || lang == "pt")
    {
        return (n == 0ULL || n == 1ULL) ? PluralCategory::One : PluralCategory::Other;
    }

    if (lang == "ru")
    {
        const std::uint64_t mod10 = n % 10ULL;
        const std::uint64_t mod100 = n % 100ULL;
        if (mod10 == 1ULL && mod100 != 11ULL)
        {
            return PluralCategory::One;
        }
        if (mod10 >= 2ULL && mod10 <= 4ULL && (mod100 < 12ULL || mod100 > 14ULL))
        {
            return PluralCategory::Few;
        }
        if (mod10 == 0ULL || (mod10 >= 5ULL && mod10 <= 9ULL) ||
            (mod100 >= 11ULL && mod100 <= 14ULL))
        {
            return PluralCategory::Many;
        }
        return PluralCategory::Other;
    }

    if (lang == "pl")
    {
        const std::uint64_t mod10 = n % 10ULL;
        const std::uint64_t mod100 = n % 100ULL;
        if (n == 1ULL)
        {
            return PluralCategory::One;
        }
        if (mod10 >= 2ULL && mod10 <= 4ULL && (mod100 < 12ULL || mod100 > 14ULL))
        {
            return PluralCategory::Few;
        }
        if ((n != 1ULL && (mod10 == 0ULL || mod10 == 1ULL)) || (mod10 >= 5ULL && mod10 <= 9ULL) ||
            (mod100 >= 12ULL && mod100 <= 14ULL))
        {
            return PluralCategory::Many;
        }
        return PluralCategory::Other;
    }

    // en, de, es, it, and unsupported fallback locales use one/other.
    return n == 1ULL ? PluralCategory::One : PluralCategory::Other;
}

PluralCategory SelectPluralCategory(std::string_view locale_tag, std::int64_t count) noexcept
{
    const auto parsed = LocaleId::Parse(locale_tag);
    return SelectPluralCategory(parsed.value_or(LocaleId{}), count);
}

} // namespace core::i18n
