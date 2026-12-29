#pragma once

#include "compat/psx/gpu/scene.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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
struct SpritePoseView;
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

[[nodiscard]] bool
ResolveFieldAssetAbi(psx::IDiscSource* disc, const char* path, std::size_t path_len,
                     std::size_t entry, const std::uint8_t* archive, std::size_t archive_size,
                     const std::uint8_t* replacement, std::size_t replacement_size,
                     std::uint32_t* out_offset, std::uint32_t* out_size,
                     bool (*append_native)(void* user, std::uint32_t key, const std::uint8_t* bytes,
                                           std::size_t size) noexcept,
                     void* native_user) noexcept;

[[nodiscard]] SceneEnvironment FieldRegion() noexcept;

// Only bounded record arrays can reach native consumers of g_AreaLoads[area].
[[nodiscard]] void* BuildFieldTable(std::span<const psx::NativeAsset> assets);

[[nodiscard]] std::uint8_t FieldEnvironmentFlags(bool paused) noexcept;
[[nodiscard]] std::uint8_t FieldSceneryLimits(int extra) noexcept;

// A restored camera can reference extended terrain packets outside the snapshot.
[[nodiscard]] psx::ScenePackets FieldPackets() noexcept;
void RestoreFieldTerrain() noexcept;

// All cells of an actor share the same signed 16.16 scale and mirror axis.
[[nodiscard]] psx::SpriteEdges SharedSpriteEdges(const psx::SpriteCell& cell, std::int32_t scale_x,
                                                 std::int32_t scale_y, bool mirror) noexcept;

enum class SpriteBank : std::uint8_t
{
    Field,
    Battle
};

struct SpriteJoint
{
    std::uint8_t u;
    std::uint8_t v;
    std::uint8_t size;
};

struct SpriteGroup
{
    SpriteJoint parent;
    SpriteJoint first;
};

// An outline follows one moving joint. A different joint can own the
// outline in another stance, e.g. when a wing folds over the spine.
struct SpriteContour
{
    SpriteJoint parent;
    std::span<const psx::SpriteCell> cells;
    std::optional<SpriteJoint> unless_present{};
    std::uint8_t side = 0; // 0 = unspecified, 1 = front, 2 = back
};

// Select a pose in the mounted bank. A staged battle slot holds a single
// animation record, while directory banks contain sections of actions.
struct SpriteCompletion
{
    SpriteBank bank = SpriteBank::Field;
    std::uint8_t section = 0;
    std::uint8_t action = 0;
    std::uint8_t pose = 0;
    std::span<const SpriteGroup> groups{};
    std::uint16_t slot_bytes = 0;
    // A mounted pack can supply a counted donor pose without editing active scripts.
    std::span<const std::uint8_t> donor_override{};
    // The first contour names the one packet that submits the whole outline.
    std::span<const SpriteContour> contours{};
};

struct WideBossFraming
{
    SpriteCompletion sprite;
    std::int8_t anchor = SceneAnchorCenter;
    std::uint8_t top_extent = 0;
    std::uint8_t left_extent = 0;
    bool wrap_party_panel = false;
};

[[nodiscard]] const WideBossFraming* BossFraming(std::uint16_t area) noexcept;
[[nodiscard]] std::span<const std::uint8_t> SpriteScripts(SpriteBank bank) noexcept;
void FrameBossStage(FieldEnvironment& environment) noexcept;

// A frame-relative attachment keeps the actor's current palette, tint and motion.
[[nodiscard]] std::size_t FieldSpriteCells(std::uint16_t pose, const psx::SpriteCell& parent,
                                           std::span<psx::SpriteCell> cells) noexcept;
[[nodiscard]] std::size_t FieldSpriteCellsFiltered(std::uint16_t pose,
                                                   const psx::SpriteCell& parent,
                                                   std::span<psx::SpriteCell> cells,
                                                   std::uint8_t suppress_sides) noexcept;
[[nodiscard]] psx::SpritePoseView QueryFieldSpritePose(std::uint16_t pose,
                                                       const psx::SpriteCell& parent) noexcept;
[[nodiscard]] std::size_t CompleteSpritePose(const SpriteCompletion& rule,
                                             std::span<const std::uint8_t> scripts,
                                             std::uint16_t pose, const psx::SpriteCell& parent,
                                             std::span<psx::SpriteCell> cells,
                                             std::uint8_t suppress_sides = 0U) noexcept;

// Only normal animation steps can change timing or select another existing pose.
[[nodiscard]] bool ValidateFieldAnimations(std::span<const std::uint8_t> original,
                                           std::span<const std::uint8_t> replacement);

[[nodiscard]] bool ResolveFieldSetup(psx::IDiscSource& disc, std::uint32_t area, FieldMap map,
                                     std::span<const std::uint8_t> original,
                                     std::span<const std::uint8_t> replacement,
                                     runtime::CheckedAsset& result);

} // namespace bof3
