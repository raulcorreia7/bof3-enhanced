#pragma once

#include "compat/psx/gpu/video.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
class PackArchive;
struct SpriteRule;

struct SpriteJointKey
{
    std::uint8_t u = 0;
    std::uint8_t v = 0;
    std::uint8_t size = 0;

    [[nodiscard]] bool operator==(const SpriteJointKey&) const noexcept = default;
};

struct SpriteExtensionTileDef
{
    std::uint32_t id = 0;
    std::string name;
    std::string stance;
    std::uint8_t side = 0; // 0 = unspecified, 1 = front, 2 = back
    SpriteJointKey parent_joint{};
    std::optional<SpriteJointKey> unless_present{};
    std::int16_t rel_x = 0;
    std::int16_t rel_y = 0;
    std::uint16_t w = 0;
    std::uint16_t h = 0;
    std::string file_1x;
    std::string file_4x;
    std::shared_ptr<const PackArchive> archive;
    std::shared_ptr<const SpriteRule> rule;
    bool indexed = false;
};

struct SpriteExtensionPack
{
    std::string name;
    std::vector<std::uint16_t> areas;
    std::vector<SpriteExtensionTileDef> tiles;
};

struct SpriteExtensionPixels
{
    int width = 0;
    int height = 0;
    int scale = 0; // 4 when file_4x is selected, 1 when file_1x is selected
    std::vector<std::uint32_t> rgba;
};

inline constexpr std::string_view kSpriteExtensionsFilename = "extensions.json";
inline constexpr std::uint8_t kSpriteSideUnspecified = 0U;
inline constexpr std::uint8_t kSpriteSideFront = 1U;
inline constexpr std::uint8_t kSpriteSideBack = 2U;

[[nodiscard]] std::optional<SpriteExtensionPack>
ParseSpriteExtensionsJson(std::string_view json_text, std::string_view pack_name = {});

[[nodiscard]] std::size_t MatchSpriteExtensionTiles(std::span<const SpriteExtensionTileDef> defs,
                                                    std::span<const std::uint8_t> active_cells,
                                                    std::size_t origin_index,
                                                    std::span<psx::SpriteExtensionTile> out,
                                                    std::uint8_t* covered_sides = nullptr) noexcept;

class SpriteExtensionRegistry
{
public:
    void Clear() noexcept;
    void MountArchive(const std::shared_ptr<const PackArchive>& archive);

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }

    [[nodiscard]] bool Empty() const noexcept { return m_defs.empty(); }

    [[nodiscard]] std::size_t Match(std::uint16_t area, std::span<const std::uint8_t> active_cells,
                                    std::size_t origin_index,
                                    std::span<psx::SpriteExtensionTile> out,
                                    std::uint8_t* covered_sides = nullptr) const noexcept;

    [[nodiscard]] psx::SpriteComposition Compose(const psx::SpriteState& state,
                                                 const psx::SpriteCell& cell) const noexcept;

    [[nodiscard]] std::optional<SpriteExtensionPixels> Decode(std::uint32_t id,
                                                              bool prefer_4x) const;

private:
    void RebuildIndex();

    std::vector<SpriteExtensionPack> m_packs;
    std::vector<SpriteExtensionTileDef> m_defs;
    std::vector<std::pair<std::uint16_t, std::vector<SpriteExtensionTileDef>>> m_by_area;
    std::uint32_t m_next_id = 1U;
    std::uint64_t m_revision = 0U;
};

} // namespace runtime
