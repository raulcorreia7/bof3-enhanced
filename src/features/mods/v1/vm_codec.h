#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

struct lua_State;

namespace modding::v1
{

inline constexpr std::size_t kXoshiroWords = 4U;

struct Xoshiro256PlusPlus
{
    std::array<std::uint64_t, kXoshiroWords> state{};

    [[nodiscard]] static Xoshiro256PlusPlus Seed(std::uint64_t base_seed,
                                                 std::string_view domain) noexcept;
    [[nodiscard]] std::uint64_t Next() noexcept;
};

struct StorageLine
{
    std::string key;
    std::variant<bool, double, std::string> value;
};

[[nodiscard]] std::uint64_t NextRng(std::uint64_t& state) noexcept;
[[nodiscard]] std::string EscapeToken(std::string_view input);
[[nodiscard]] std::string UnescapeToken(std::string_view input);

[[nodiscard]] bool IsValidCustomEvent(std::string_view name) noexcept;
[[nodiscard]] std::string EncodeCustomPayload(lua_State* state, int index);
void DecodeCustomPayload(lua_State* state, std::string_view payload);

[[nodiscard]] std::string SerializeStorageTable(lua_State* thread, int storage_ref);
[[nodiscard]] bool ParseStorageBlob(std::string_view encoded, std::vector<StorageLine>& entries);
void PushStorageValue(lua_State* state, const std::variant<bool, double, std::string>& value);

}
