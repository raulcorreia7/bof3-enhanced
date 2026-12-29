#include "engine/core/text/semver.h"

#include "engine/core/text/strings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace core
{
namespace
{

template <typename T> [[nodiscard]] int CompareOrder(const T& lhs, const T& rhs) noexcept
{
    if (lhs < rhs)
    {
        return -1;
    }
    return lhs > rhs ? 1 : 0;
}

template <typename UInt>
[[nodiscard]] bool ParseUintPart(std::string_view part, UInt& out,
                                 bool allow_leading_zeros) noexcept
{
    if (part.empty() || (!allow_leading_zeros && part.size() > 1U && part.front() == '0'))
    {
        return false;
    }
    if (!std::ranges::all_of(part, [](char ch) noexcept { return ch >= '0' && ch <= '9'; }))
    {
        return false;
    }
    const auto [ptr, ec] = std::from_chars(part.data(), part.data() + part.size(), out);
    return ec == std::errc{} && ptr == part.data() + part.size();
}

[[nodiscard]] std::string_view TakeDotIdentifier(std::string_view& rest) noexcept
{
    const std::size_t dot = rest.find('.');
    if (dot == std::string_view::npos)
    {
        const std::string_view part = rest;
        rest = {};
        return part;
    }
    const std::string_view part = rest.substr(0U, dot);
    rest.remove_prefix(dot + 1U);
    return part;
}

[[nodiscard]] int CompareAsciiCaseInsensitive(std::string_view lhs, std::string_view rhs) noexcept
{
    const std::size_t common = std::min(lhs.size(), rhs.size());
    for (std::size_t i = 0U; i < common; ++i)
    {
        const auto a = static_cast<unsigned char>(string::ToLowerAsciiChar(lhs[i]));
        const auto b = static_cast<unsigned char>(string::ToLowerAsciiChar(rhs[i]));
        if (a != b)
        {
            return a < b ? -1 : 1;
        }
    }
    return CompareOrder(lhs.size(), rhs.size());
}

[[nodiscard]] int ComparePrereleaseIdentifier(std::string_view lhs, std::string_view rhs,
                                              SemVerCompareOptions options) noexcept
{
    std::uint64_t lhs_num = 0U;
    std::uint64_t rhs_num = 0U;
    const bool lhs_is_num = ParseUintPart(lhs, lhs_num, false);
    const bool rhs_is_num = ParseUintPart(rhs, rhs_num, false);
    if (lhs_is_num && rhs_is_num)
    {
        return CompareOrder(lhs_num, rhs_num);
    }
    if (lhs_is_num != rhs_is_num)
    {
        return lhs_is_num ? -1 : 1;
    }
    return options.case_insensitive_prerelease ? CompareAsciiCaseInsensitive(lhs, rhs)
                                               : CompareOrder(lhs, rhs);
}

[[nodiscard]] int ComparePrerelease(std::string_view lhs, std::string_view rhs,
                                    SemVerCompareOptions options) noexcept
{
    if (lhs.empty() || rhs.empty())
    {
        return CompareOrder(lhs.empty(), rhs.empty());
    }
    while (!lhs.empty() && !rhs.empty())
    {
        const std::string_view a = TakeDotIdentifier(lhs);
        const std::string_view b = TakeDotIdentifier(rhs);
        if (const int cmp = ComparePrereleaseIdentifier(a, b, options); cmp != 0)
        {
            return cmp;
        }
    }
    return CompareOrder(rhs.empty(), lhs.empty());
}

} // namespace

std::optional<SemVer> ParseSemVer(std::string_view text, SemVerParseOptions options)
{
    if (options.allow_v_prefix &&
        (text.starts_with('v') || (options.allow_uppercase_v && text.starts_with('V'))))
    {
        text.remove_prefix(1U);
    }
    if (const std::size_t plus = text.find('+'); plus != std::string_view::npos)
    {
        text = text.substr(0U, plus);
    }
    std::string prerelease;
    if (const std::size_t dash = text.find('-'); dash != std::string_view::npos)
    {
        const std::string_view pre = text.substr(dash + 1U);
        if (pre.empty() && !options.allow_empty_prerelease)
        {
            return std::nullopt;
        }
        prerelease.assign(pre);
        text = text.substr(0U, dash);
    }
    if (text.empty())
    {
        return std::nullopt;
    }

    std::array<std::uint32_t, 4> parts{};
    const std::size_t limit = std::min<std::size_t>(options.max_parts, parts.size());
    std::size_t count = 0U;
    while (true)
    {
        const std::size_t dot = text.find('.');
        const std::string_view part = text.substr(0U, dot);
        if (count >= limit || !ParseUintPart(part, parts[count], options.allow_leading_zeros))
        {
            return std::nullopt;
        }
        ++count;
        if (dot == std::string_view::npos)
        {
            break;
        }
        text.remove_prefix(dot + 1U);
    }
    if (count < options.min_parts)
    {
        return std::nullopt;
    }

    return SemVer{
        .major = parts[0],
        .minor = parts[1],
        .patch = parts[2],
        .revision = parts[3],
        .prerelease = std::move(prerelease),
    };
}

int CompareSemVer(SemVerView lhs, SemVerView rhs, SemVerCompareOptions options) noexcept
{
    if (lhs.major != rhs.major)
    {
        return CompareOrder(lhs.major, rhs.major);
    }
    if (lhs.minor != rhs.minor)
    {
        return CompareOrder(lhs.minor, rhs.minor);
    }
    if (lhs.patch != rhs.patch)
    {
        return CompareOrder(lhs.patch, rhs.patch);
    }
    if (lhs.revision != rhs.revision)
    {
        return CompareOrder(lhs.revision, rhs.revision);
    }
    return ComparePrerelease(lhs.prerelease, rhs.prerelease, options);
}

int CompareSemVer(const SemVer& lhs, const SemVer& rhs, SemVerCompareOptions options) noexcept
{
    return CompareSemVer(SemVerView{lhs.major, lhs.minor, lhs.patch, lhs.revision, lhs.prerelease},
                         SemVerView{rhs.major, rhs.minor, rhs.patch, rhs.revision, rhs.prerelease},
                         options);
}

} // namespace core
