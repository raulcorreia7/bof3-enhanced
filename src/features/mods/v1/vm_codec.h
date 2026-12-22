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
inline constexpr std::size_t kDefaultMaxStorageEntries = 16384U;
inline constexpr std::size_t kDefaultMaxStorageBytes = 2UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kUnblockedMaxStorageEntries = 65536U;
inline constexpr std::size_t kUnblockedMaxStorageBytes = 16UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kDefaultMaxCustomPayloadBytes = 4096U;
inline constexpr std::size_t kUnblockedMaxCustomPayloadBytes = 256UZ * 1024UZ;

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
                               std::size_t max_bytes = kUnblockedMaxCustomPayloadBytes);
bool DecodeValue(lua_State* state, std::string_view payload);
[[nodiscard]] std::string FormatLuaValue(lua_State* state, int index);

[[nodiscard]] bool IsValidCustomEvent(std::string_view name) noexcept;
[[nodiscard]] std::string
EncodeCustomPayload(lua_State* state, int index,
                    std::size_t max_bytes = kDefaultMaxCustomPayloadBytes);
void DecodeCustomPayload(lua_State* state, std::string_view payload);

[[nodiscard]] std::string SerializeStorageTable(lua_State* thread, int storage_ref,
                                                std::size_t max_entries = kDefaultMaxStorageEntries,
                                                std::size_t max_bytes = kDefaultMaxStorageBytes);
[[nodiscard]] bool ParseStorageBlob(std::string_view encoded, std::vector<StorageLine>& entries,
                                    std::size_t max_entries = kDefaultMaxStorageEntries,
                                    std::size_t max_bytes = kDefaultMaxStorageBytes);
void PushStorageValue(lua_State* state, const StorageValue& value);

}
