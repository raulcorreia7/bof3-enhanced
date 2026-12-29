#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace core
{

struct SemVer
{
    std::uint32_t major = 0U;
    std::uint32_t minor = 0U;
    std::uint32_t patch = 0U;
    std::uint32_t revision = 0U;
    std::string prerelease{};
};

struct SemVerView
{
    std::uint32_t major = 0U;
    std::uint32_t minor = 0U;
    std::uint32_t patch = 0U;
    std::uint32_t revision = 0U;
    std::string_view prerelease{};
};

struct SemVerParseOptions
{
    bool allow_v_prefix = true;
    bool allow_uppercase_v = false;
    bool allow_leading_zeros = false;
    bool allow_empty_prerelease = false;
    std::uint8_t min_parts = 2U;
    std::uint8_t max_parts = 3U;
};

struct SemVerCompareOptions
{
    bool case_insensitive_prerelease = false;
};

[[nodiscard]] std::optional<SemVer> ParseSemVer(std::string_view text,
                                                SemVerParseOptions options = {});
[[nodiscard]] int CompareSemVer(SemVerView lhs, SemVerView rhs,
                                SemVerCompareOptions options = {}) noexcept;
[[nodiscard]] int CompareSemVer(const SemVer& lhs, const SemVer& rhs,
                                SemVerCompareOptions options = {}) noexcept;

} // namespace core
