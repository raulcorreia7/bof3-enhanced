#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace bof3
{
struct TextSlot
{
    std::size_t offset;
    std::size_t length;
    std::size_t first_slot;
};

using TextTable = std::vector<TextSlot>;

[[nodiscard]] std::optional<TextTable> IndexMessages(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::optional<std::vector<TextTable>>
IndexResources(std::span<const std::uint8_t> bytes);

struct TextKey
{
    std::string_view table;
    std::size_t slot;
};

template <typename Provider>
    requires requires(const Provider& lookup, TextKey id) {
        { lookup(id) } -> std::same_as<std::string_view>;
    }
[[nodiscard]] std::string_view ResolveText(std::span<const TextSlot> slots, TextKey key,
                                           const Provider& provider)
{
    if (key.slot >= slots.size() || slots[key.slot].length == 0)
    {
        return {};
    }
    const std::string_view exact = provider(key);
    const auto first = slots[key.slot].first_slot;
    if (!exact.empty() || first == key.slot)
    {
        return exact;
    }
    return provider(TextKey{key.table, first});
}
}
