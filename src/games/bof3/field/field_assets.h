#pragma once

#include "compat/psx/gpu/scene.h"

#include <array>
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
struct ScenePackets;
struct SpriteCell;
struct SpriteEdges;
}

namespace bof3
{

// Native keys 0..199 identify setup streams. The following 200 identify exit tables.
inline constexpr std::uint32_t kFieldAreas = 200;
inline constexpr std::size_t kFieldExitBytes = 12;

inline constexpr std::uint32_t kFieldSetupProgram = 0x801F2C00U;

// Type 7 actors are indexed by formation position, not by the enemy's stats row.
struct BattleEntry
{
    std::uint16_t scene;
    std::uint16_t half_x;
    std::uint16_t half_y;
};

using BattleEntries = std::array<BattleEntry, 8>;
[[nodiscard]] BattleEntries FieldBattleEntries(psx::IDiscSource& disc, std::uint32_t area,
                                               std::span<const std::uint8_t> program);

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

[[nodiscard]] SceneEnvironment FieldRegion() noexcept;

// Only bounded record arrays can reach native consumers of g_AreaLoads[area].
[[nodiscard]] void* BuildFieldTable(std::span<const psx::NativeAsset> assets);

[[nodiscard]] std::uint8_t FieldEnvironmentFlags(bool paused) noexcept;
[[nodiscard]] std::uint8_t FieldSceneryLimits() noexcept;

// A restored camera can reference extended terrain packets outside the snapshot.
[[nodiscard]] psx::ScenePackets FieldPackets() noexcept;
void RestoreFieldTerrain() noexcept;

// All cells of an actor share the same signed 16.16 scale and mirror axis.
[[nodiscard]] psx::SpriteEdges SharedSpriteEdges(const psx::SpriteCell& cell, std::int32_t scale_x,
                                                 std::int32_t scale_y, bool mirror) noexcept;

// A frame-relative attachment keeps the actor's current palette, tint and motion.
[[nodiscard]] std::size_t FieldSpriteCells(std::uint16_t pose, const psx::SpriteCell& parent,
                                           std::span<psx::SpriteCell> cells) noexcept;
[[nodiscard]] std::size_t CompleteFieldPose(std::span<const std::uint8_t> scripts,
                                            std::uint16_t pose, const psx::SpriteCell& parent,
                                            std::span<psx::SpriteCell> cells) noexcept;

// Only normal animation steps can change timing or select another existing pose.
[[nodiscard]] bool ValidateFieldAnimations(std::span<const std::uint8_t> original,
                                           std::span<const std::uint8_t> replacement);

[[nodiscard]] bool ResolveFieldSetup(psx::IDiscSource& disc, std::uint32_t area, FieldMap map,
                                     std::span<const std::uint8_t> original,
                                     std::span<const std::uint8_t> replacement,
                                     runtime::CheckedAsset& result);

} // namespace bof3
