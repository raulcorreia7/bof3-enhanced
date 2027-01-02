#pragma once

#include "engine/media/spell_recipe.h"
#include "engine/platform/video/render_overrides.h"
#include "sdk/runtime/presentation.h"

#include <ankerl/unordered_dense.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
class PackArchive;

struct MaterialImage
{
    const PackArchive* archive = nullptr;
    std::string path{};
    std::size_t layer = 0;
    MaterialAbi::ChannelState state = MaterialAbi::kUnset;
    MaterialAbi::ChannelHint hint = MaterialAbi::kNoHint;
    float strength = 1.0F;
};

using MaterialView = std::array<const MaterialImage*, MaterialAbi::kMaterialChannels>;
using PresentationLayer = std::shared_ptr<const PackArchive>;

struct MaterialKey
{
    int width;
    int height;
    std::uint64_t painted;
    std::uint64_t raw;
    std::uint16_t area;
    std::string_view surface;
};

// Built on the session thread. The texture owner swaps the entire index between frames.
// Path views point into the immutable archive directories, never a TOML parse tree.
class PresentationAssets
{
public:
    [[nodiscard]] bool Build(std::vector<PresentationLayer> layers);

    [[nodiscard]] bool HasTextures() const noexcept
    {
        return !m_cells.empty() || HasScopedMaterials() || HasIcons();
    }

    [[nodiscard]] bool HasIcons() const noexcept { return !m_icons.empty(); }

    [[nodiscard]] bool HasSpells() const noexcept
    {
        return !m_abilities.empty() || !m_modules.empty();
    }

    [[nodiscard]] bool HasScopedMaterials() const noexcept { return !m_surfaces.empty(); }

    [[nodiscard]] bool NeedsRgbaHash() const noexcept { return m_painted; }

    [[nodiscard]] bool MayOverrideSize(int width, int height) const noexcept
    {
        return HasScopedMaterials() || m_cells.contains({width, height});
    }

    [[nodiscard]] bool UsesPalette() const noexcept { return m_indexed; }

    [[nodiscard]] std::span<const PresentationLayer> Layers() const noexcept { return m_layers; }

    [[nodiscard]] const PackArchive* Icon(std::string_view path) const noexcept;
    [[nodiscard]] PresentationLayer Retain(const PackArchive& archive) const;
    [[nodiscard]] MaterialView Resolve(const MaterialKey& key) const noexcept;
    [[nodiscard]] std::shared_ptr<const SpellRecipe> Spell(std::uint16_t ability,
                                                           std::uint16_t module) const noexcept;

    [[nodiscard]] const platform::gfx::RenderOverrides& Lighting() const noexcept
    {
        return m_lighting;
    }

private:
    using Slots = std::array<std::size_t, MaterialAbi::kMaterialChannels>;
    using SpellMap = ankerl::unordered_dense::map<std::uint16_t, std::shared_ptr<SpellRecipe>>;
    [[nodiscard]] bool ReadLayer(std::size_t layer);
    [[nodiscard]] bool ReadDocument(std::size_t layer, std::string_view path);
    [[nodiscard]] bool ReadMaterial(std::size_t layer, std::string_view id, std::string_view text);
    [[nodiscard]] bool BindImage(MaterialImage& image, std::string_view id,
                                 std::string_view ref) const;
    void IndexImage(std::size_t layer, std::string_view path);
    [[nodiscard]] Slots* Select(std::string_view id);
    void Assign(Slots& slots, std::size_t slot, MaterialImage image);
    void Merge(MaterialView& view, const Slots& slots) const noexcept;

    std::vector<PresentationLayer> m_layers;
    std::vector<MaterialImage> m_images;

    struct CellMaterials
    {
        ankerl::unordered_dense::map<std::uint64_t, Slots> raw;
        ankerl::unordered_dense::map<std::uint64_t, Slots> painted;
    };

    ankerl::unordered_dense::map<std::pair<int, int>, CellMaterials> m_cells;
    ankerl::unordered_dense::map<std::pair<std::uint16_t, std::string_view>, Slots> m_surfaces;
    ankerl::unordered_dense::map<std::string_view, const PackArchive*> m_icons;
    platform::gfx::RenderOverrides m_lighting;
    SpellMap m_abilities;
    SpellMap m_modules;
    bool m_painted = false;
    bool m_indexed = false;
};
} // namespace runtime
