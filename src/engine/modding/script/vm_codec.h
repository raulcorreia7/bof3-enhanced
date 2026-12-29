#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

struct lua_State;

namespace modding
{

inline constexpr std::size_t kXoshiroWords = 4U;

struct Xoshiro256PlusPlus
{
    std::array<std::uint64_t, kXoshiroWords> state{};

    [[nodiscard]] static Xoshiro256PlusPlus Seed(std::uint64_t base_seed,
                                                 std::string_view domain) noexcept;
    [[nodiscard]] std::uint64_t Next() noexcept;
};

struct EncodedValue
{
    std::string payload;
};

using StorageValue = std::variant<bool, double, std::string, EncodedValue>;

struct StorageLine
{
    std::string key;
    StorageValue value;
};

[[nodiscard]] std::uint64_t NextRng(std::uint64_t& state) noexcept;
[[nodiscard]] std::string EscapeToken(std::string_view input);
[[nodiscard]] std::string UnescapeToken(std::string_view input);

[[nodiscard]] bool EncodeValue(lua_State* state, int index, std::string& out,
                               std::size_t max_bytes = std::numeric_limits<std::size_t>::max());
bool DecodeValue(lua_State* state, std::string_view payload);
[[nodiscard]] std::string FormatLuaValue(lua_State* state, int index);

[[nodiscard]] bool IsValidCustomEvent(std::string_view name) noexcept;
[[nodiscard]] std::string
EncodeCustomPayload(lua_State* state, int index,
                    std::size_t max_bytes = std::numeric_limits<std::size_t>::max());
void DecodeCustomPayload(lua_State* state, std::string_view payload);

[[nodiscard]] std::string
SerializeStorageTable(lua_State* thread, int storage_ref,
                      std::size_t max_entries = std::numeric_limits<std::size_t>::max(),
                      std::size_t max_bytes = std::numeric_limits<std::size_t>::max());
[[nodiscard]] bool
ParseStorageBlob(std::string_view encoded, std::vector<StorageLine>& entries,
                 std::size_t max_entries = std::numeric_limits<std::size_t>::max(),
                 std::size_t max_bytes = std::numeric_limits<std::size_t>::max());
void PushStorageValue(lua_State* state, const StorageValue& value);

}
