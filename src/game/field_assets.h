#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace runtime
{
struct CheckedAsset;
}

namespace psx
{
class IDiscSource;
struct NativeAsset;
}

namespace bof3
{

// Native keys 0..199 identify setup streams. The following 200 identify exit tables.
inline constexpr std::uint32_t kFieldAreas = 200;
inline constexpr std::size_t kFieldExitBytes = 12;

struct FieldMap
{
    std::uint8_t width;
    std::uint8_t height;
    std::span<const std::uint8_t> scenes;
};

[[nodiscard]] bool ResolveFieldAsset(psx::IDiscSource& disc, std::string_view path,
                                     std::size_t entry, std::span<const std::uint8_t> archive,
                                     std::span<const std::uint8_t> replacement,
                                     runtime::CheckedAsset& result);

// Only bounded record arrays can reach native consumers of g_AreaLoads[area].
[[nodiscard]] void* BuildFieldTable(std::span<const psx::NativeAsset> assets);

// Only normal animation steps can change timing or select another existing pose.
[[nodiscard]] bool ValidateFieldAnimations(std::span<const std::uint8_t> original,
                                           std::span<const std::uint8_t> replacement);

[[nodiscard]] bool ResolveFieldSetup(psx::IDiscSource& disc, std::uint32_t area, FieldMap map,
                                     std::span<const std::uint8_t> original,
                                     std::span<const std::uint8_t> replacement,
                                     runtime::CheckedAsset& result);

} // namespace game
