#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::i18n
{

struct LocaleId
{
    std::string language;
    std::string script;
    std::string region;

    [[nodiscard]] bool Empty() const noexcept { return language.empty(); }

    [[nodiscard]] std::string Canonical() const;
    [[nodiscard]] std::string LowerTag() const;

    [[nodiscard]] std::vector<LocaleId> ParentChain() const;
    [[nodiscard]] bool Matches(const LocaleId& candidate) const noexcept;
    [[nodiscard]] std::optional<std::size_t>
    BestMatchIndex(std::span<const LocaleId> available) const;

    [[nodiscard]] static std::optional<LocaleId> Parse(std::string_view tag);

    [[nodiscard]] bool operator==(const LocaleId& other) const noexcept = default;
};

} // namespace core::i18n
