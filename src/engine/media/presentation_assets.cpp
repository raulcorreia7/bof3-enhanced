#include "engine/media/presentation_assets.h"

#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/media/textures.h"
#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <ranges>
#include <utility>

namespace runtime
{
namespace
{
using namespace std::string_view_literals;

constexpr std::array kChannels{"albedo"sv,   "normal"sv, "orm"sv,
                               "emissive"sv, "height"sv, "palette_lut"sv};
static_assert(kChannels.size() == MaterialAbi::kMaterialChannels);

bool SafeKey(std::string_view key)
{
    return core::fs::IsSafeRelativePath(key) &&
           key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-._/") == key.npos;
}

std::string_view Stem(std::string_view path, std::string_view prefix, std::string_view suffix)
{
    path.remove_prefix(prefix.size());
    path.remove_suffix(suffix.size());
    return path;
}

bool FindRef(MaterialImage& image, const PackArchive& layer, std::string_view path)
{
    if (layer.Find(path) != PackEntry::File)
    {
        return false;
    }
    image.archive = &layer;
    image.path = path;
    return true;
}

bool IsMasked(std::span<const PresentationLayer> layers, std::string_view path)
{
    return std::ranges::any_of(layers,
                               [path](const auto& layer)
                               {
                                   const auto kind = layer->Find(path);
                                   return kind == PackEntry::Hidden || kind == PackEntry::Directory;
                               });
}

bool ParseHint(MaterialImage& image, const toml::table& channel, std::size_t slot)
{
    const auto* format = channel.get("format");
    const auto* kind = channel.get("kind");
    if (format && kind)
    {
        return false;
    }
    if (format || kind)
    {
        const auto hint = (format ? format : kind)->value_or(""sv);
        if (slot == MaterialAbi::kNormal && hint == "rg_xy")
        {
            image.hint = MaterialAbi::kNormalXy;
        }
        else if (slot == MaterialAbi::kNormal && hint == "rgb_xyz")
        {
            image.hint = MaterialAbi::kNormalXyz;
        }
        else if (slot == MaterialAbi::kAlbedo && hint == "index8")
        {
            image.hint = MaterialAbi::kIndex8;
        }
        else if (slot == MaterialAbi::kEmissive && hint == "mask")
        {
            image.hint = MaterialAbi::kEmissionMask;
        }
        else
        {
            return false;
        }
    }
    const auto strength = channel["strength"].value<double>();
    if (channel.contains("strength"))
    {
        if (!strength || !std::isfinite(*strength) || *strength < 0.0 || *strength > 1.0 ||
            (slot != MaterialAbi::kNormal && slot != MaterialAbi::kHeight))
        {
            return false;
        }
        image.strength = static_cast<float>(*strength);
    }
    const bool color = slot == MaterialAbi::kAlbedo || slot == MaterialAbi::kPaletteLut;
    if (channel.contains("space") &&
        channel["space"].value<std::string_view>() != (color ? "srgb"sv : "linear"sv))
    {
        return false;
    }
    return std::ranges::all_of(channel,
                               [](const auto& entry)
                               {
                                   const auto key = entry.first.str();
                                   return key == "ref" || key == "space" || key == "format" ||
                                          key == "strength" || key == "kind";
                               });
}

bool ChannelRef(const toml::node& node, std::size_t slot, MaterialImage& image,
                std::string_view& ref)
{
    if (const auto* table = node.as_table())
    {
        if (table->size() == 1 && (*table)["clear"].value_exact<bool>() == true)
        {
            ref = "none";
            return true;
        }
        if (!ParseHint(image, *table, slot))
        {
            return false;
        }
        ref = (*table)["ref"].value_or(""sv);
    }
    else
    {
        ref = node.value_or(""sv);
    }
    return !ref.empty();
}

bool ValidateMaterial(const toml::table& doc, std::string_view id)
{
    if (doc["schema"].value_exact<std::int64_t>() != 1 ||
        (doc.contains("id") && doc["id"].value<std::string_view>() != id) ||
        (doc.contains("inherit") && !doc["inherit"].is_boolean()) ||
        (doc.contains("channels") && !doc["channels"].is_table()))
    {
        return false;
    }
    const auto mode = doc["mode"].value_or("auto"sv);
    if (doc.contains("mode") &&
        (!doc["mode"].is_string() || (mode != "auto" && mode != "indexed" && mode != "pbr")))
    {
        return false;
    }
    for (const auto& [key, value] : doc)
    {
        const auto name = key.str();
        if (name != "schema" && name != "id" && name != "inherit" && name != "channels" &&
            name != "mode" && !std::ranges::contains(kChannels, name))
        {
            return false;
        }
    }
    if (const auto* channels = doc["channels"].as_table())
    {
        for (const auto& [key, value] : *channels)
        {
            if (doc.contains(key.str()) || !std::ranges::contains(kChannels, key.str()))
            {
                return false;
            }
        }
    }
    return true;
}
} // namespace

bool PresentationAssets::BindImage(MaterialImage& image, std::string_view id,
                                   std::string_view ref) const
{
    const bool semantic = ref.starts_with("assets/");
    const bool typed = ref.starts_with("textures:") || ref.starts_with("sprites:");
    if (typed)
    {
        std::string path = std::format("assets/{}", ref);
        path[path.find(':')] = '/';
        if (!SafeKey(path))
        {
            return false;
        }
        for (const auto& layer : m_layers | std::views::reverse)
        {
            for (const auto suffix : kPresentationImageExtensions)
            {
                if (FindRef(image, *layer, path + std::string(suffix)))
                {
                    return true;
                }
            }
            if (layer->Find(path) == PackEntry::Hidden)
            {
                return false;
            }
        }
        return false;
    }
    if (!SafeKey(ref))
    {
        return false;
    }
    if (semantic)
    {
        if (!IsPresentationImage(ClassifyPresentationAsset(ref)))
        {
            return false;
        }
        for (const auto& layer : m_layers | std::views::reverse)
        {
            const auto entry = layer->Find(ref);
            if (entry != PackEntry::Missing)
            {
                return entry == PackEntry::File && FindRef(image, *layer, ref);
            }
        }
        return false;
    }
    const auto separator = id.rfind('/');
    const auto sibling = separator == id.npos ? ""sv : id.substr(0, separator + 1U);
    const auto path = ref.starts_with("textures/") || ref.starts_with("sprites/")
                          ? std::format("assets/{}", ref)
                          : std::format("assets/materials/{}{}", sibling, ref);
    return IsPresentationImage(ClassifyPresentationAsset(path)) &&
           FindRef(image, *m_layers[image.layer], path);
}

bool PresentationAssets::ReadMaterial(std::size_t layer, std::string_view id, std::string_view text)
{
    auto parsed = toml::parse(text);
    if (!parsed || !ValidateMaterial(parsed.table(), id))
    {
        return false;
    }
    auto* slots = Select(id);
    if (!slots)
    {
        return false;
    }
    const auto& doc = parsed.table();
    const auto* channels = doc["channels"].as_table();
    const bool inherit = doc["inherit"].value_or(true);
    for (std::size_t slot = 0; slot < kChannels.size(); ++slot)
    {
        auto key = kChannels[slot];
        const auto* node = doc.get(key);
        if (!node && channels)
        {
            node = channels->get(key);
        }
        if (!node && inherit)
        {
            continue;
        }
        MaterialImage image{.layer = layer, .state = MaterialAbi::kClear};
        std::string_view ref = "none";
        if (node && !ChannelRef(*node, slot, image, ref))
        {
            return false;
        }
        if (ref != "none")
        {
            image.state = MaterialAbi::kSet;
            if (slot == MaterialAbi::kAlbedo && doc["mode"].value_or(""sv) == "indexed")
            {
                image.hint = MaterialAbi::kIndex8;
            }
            if (!BindImage(image, id, ref))
            {
                return false;
            }
        }
        Assign(*slots, slot, std::move(image));
    }
    return true;
}

PresentationAssets::Slots* PresentationAssets::Select(std::string_view id)
{
    if (id.starts_with("areas/"))
    {
        id.remove_prefix("areas/"sv.size());
        std::uint16_t area = 0;
        const auto* start = id.data();
        const auto* end = start + id.size();
        const auto number = std::from_chars(start, end, area);
        if (number.ec != std::errc{} || number.ptr == end || *number.ptr != '/')
        {
            return nullptr;
        }
        const std::string_view surface(number.ptr + 1, end);
        constexpr std::array supported{"actor"sv,  "effect"sv, "glass"sv,
                                       "ground"sv, "lamp"sv,   "raised"sv};
        return std::ranges::contains(supported, surface) ? &m_surfaces[{area, surface}] : nullptr;
    }
    // Parse dump keys once at mount. Pose preflight runs for each visible cell.
    const bool raw = id.starts_with("tex-");
    if (raw)
    {
        id.remove_prefix(4);
    }
    const auto* start = id.data();
    const auto* end = start + id.size();
    int width = 0;
    int height = 0;
    const auto w = std::from_chars(start, end, width);
    if (w.ec != std::errc{} || width <= 0 || w.ptr == end || *w.ptr != 'x')
    {
        return nullptr;
    }
    const auto h = std::from_chars(w.ptr + 1, end, height);
    constexpr auto hash_digits = sizeof(std::uint64_t) * 2;
    if (h.ec != std::errc{} || height <= 0 || end - h.ptr != hash_digits + 1 || *h.ptr != '-')
    {
        return nullptr;
    }
    std::uint64_t digest = 0;
    const auto parsed = std::from_chars(h.ptr + 1, end, digest, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
    {
        return nullptr;
    }
    auto& cells = m_cells[{width, height}];
    m_painted |= !raw;
    return raw ? &cells.raw[digest] : &cells.painted[digest];
}

void PresentationAssets::Assign(Slots& slots, std::size_t slot, MaterialImage image)
{
    m_indexed |= slot == MaterialAbi::kPaletteLut || image.hint == MaterialAbi::kIndex8;
    auto& index = slots[slot];
    if (index == 0U)
    {
        m_images.push_back(std::move(image));
        index = m_images.size();
    }
    else
    {
        m_images[index - 1U] = std::move(image);
    }
}

namespace
{
struct Namespace
{
    std::string_view prefix;
    std::size_t slot;
};

constexpr std::array kPaths{
    Namespace{"media/render/", MaterialAbi::kAlbedo},
    Namespace{"media/emissive/", MaterialAbi::kEmissive},
    Namespace{"media/normals/", MaterialAbi::kNormal},
    Namespace{"media/orm/", MaterialAbi::kOrm},
    Namespace{"assets/textures/", MaterialAbi::kAlbedo},
    Namespace{"assets/sprites/", MaterialAbi::kAlbedo},
};

bool PreferImage(std::string_view next, std::string_view current)
{
    if (next.starts_with("assets/") != current.starts_with("assets/"))
    {
        return next.starts_with("assets/");
    }
    if (next.starts_with("media/"))
    {
        return next.ends_with(".rgba") || next < current;
    }
    const auto rank = [](std::string_view path)
    { return std::ranges::find(kPresentationImageExtensions, path.substr(path.rfind('.'))); };
    return rank(next) < rank(current);
}
} // namespace

void PresentationAssets::IndexImage(std::size_t layer, std::string_view path)
{
    if (path.starts_with("media/items/"))
    {
        m_icons.insert_or_assign(path, m_layers[layer].get());
        return;
    }
    const auto ns = std::ranges::find_if(kPaths, [path](const auto& entry)
                                         { return path.starts_with(entry.prefix); });
    if (ns == kPaths.end() || (!IsPresentationImage(ClassifyPresentationAsset(path)) &&
                               !path.ends_with(".png") && !path.ends_with(".rgba")))
    {
        return;
    }
    auto id = Stem(path, ns->prefix, path.substr(path.rfind('.')));
    auto slot = ns->slot;
    if (path.starts_with("media/"))
    {
        const auto suffix = EmissionSuffix(path);
        if (!suffix.empty())
        {
            id.remove_suffix(suffix.size());
            slot = MaterialAbi::kEmissive;
        }
    }
    auto* slots = Select(id);
    if (!slots)
    {
        return;
    }
    const auto index = (*slots)[slot];
    if (index)
    {
        const auto& old = m_images[index - 1U];
        if (layer == old.layer && !PreferImage(path, old.path))
        {
            return;
        }
    }
    Assign(*slots, slot,
           {.archive = m_layers[layer].get(),
            .path = std::string(path),
            .layer = layer,
            .state = MaterialAbi::kSet});
}

bool PresentationAssets::ReadDocument(std::size_t layer, std::string_view path)
{
    const auto bytes = m_layers[layer]->ReadAll(path);
    if (!bytes || bytes->empty())
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    if (path == kRenderSettingsPath)
    {
        return platform::gfx::MergeRenderOverridesTOML(text, m_lighting);
    }
    if (!SafeKey(path))
    {
        return false;
    }
    switch (ClassifyPresentationAsset(path))
    {
    case PresentationAsset::Material:
        return ReadMaterial(layer, Stem(path, "assets/materials/", ".mat.toml"), text);
    case PresentationAsset::Lighting:
        return platform::gfx::MergeLightingDocument(Stem(path, "assets/lighting/", ".toml"), text,
                                                    m_lighting);
    case PresentationAsset::Spell:
    {
        const auto id = Stem(path, "assets/spells/", ".vfx.toml");
        const auto key = ParseSpellKey(id);
        if (!key)
        {
            return false;
        }
        auto& recipe = (key->ability ? m_abilities : m_modules)[key->id];
        if (!recipe)
        {
            recipe = std::make_shared<SpellRecipe>();
        }
        return MergeSpellRecipe(id, text, *recipe);
    }
    default:
        return false;
    }
}

bool PresentationAssets::ReadLayer(std::size_t layer)
{
    std::vector<std::string_view> docs;
    const auto upper = std::span(m_layers).subspan(layer + 1U);
    for (const auto path : m_layers[layer]->Files())
    {
        if ((!path.starts_with("assets/") && !path.starts_with("media/")) || IsMasked(upper, path))
        {
            continue;
        }
        const auto kind = ClassifyPresentationAsset(path);
        if (kind == PresentationAsset::Lighting || kind == PresentationAsset::Material ||
            kind == PresentationAsset::Spell || path == kRenderSettingsPath)
        {
            docs.push_back(path);
        }
        else
        {
            IndexImage(layer, path);
        }
    }
    // Explicit documents win over standalone image defaults in the same layer.
    std::ranges::sort(
        docs, [](auto a, auto b)
        { return a == kRenderSettingsPath ? b != a : b != kRenderSettingsPath && a < b; });
    for (const auto path : docs)
    {
        if (!ReadDocument(layer, path))
        {
            core::Log::Warn("disc", "Invalid presentation document {} in layer {}", path, layer);
            return false;
        }
    }
    return true;
}

bool PresentationAssets::Build(std::vector<PresentationLayer> layers)
{
    m_layers = std::move(layers);
    for (std::size_t i = 0; i < m_layers.size(); ++i)
    {
        if (!ReadLayer(i))
        {
            return false;
        }
    }
    return true;
}

const PackArchive* PresentationAssets::Icon(std::string_view path) const noexcept
{
    const auto it = m_icons.find(path);
    return it != m_icons.end() ? it->second : nullptr;
}

PresentationLayer PresentationAssets::Retain(const PackArchive& archive) const
{
    const auto it = std::ranges::find(m_layers, &archive, &PresentationLayer::get);
    return it != m_layers.end() ? *it : nullptr;
}

void PresentationAssets::Merge(MaterialView& view, const Slots& slots) const noexcept
{
    for (std::size_t i = 0; i < view.size(); ++i)
    {
        const auto index = slots[i];
        if (!index)
        {
            continue;
        }
        const auto& claim = m_images[index - 1U];
        if (!view[i] || view[i]->layer <= claim.layer)
        {
            view[i] = &claim;
        }
    }
}

MaterialView PresentationAssets::Resolve(const MaterialKey& material) const noexcept
{
    const auto& [width, height, painted, raw, area, surface] = material;
    MaterialView result{};
    const auto merge = [&](const auto& map, const auto& key)
    {
        if (const auto it = map.find(key); it != map.end())
        {
            Merge(result, it->second);
        }
    };
    if (!surface.empty() && HasScopedMaterials())
    {
        merge(m_surfaces, std::pair{area, surface});
    }
    if (const auto cells = m_cells.find({width, height}); cells != m_cells.end())
    {
        if (raw != 0U)
        {
            merge(cells->second.raw, raw);
        }
        merge(cells->second.painted, painted);
    }
    return result;
}

std::shared_ptr<const SpellRecipe> PresentationAssets::Spell(std::uint16_t ability,
                                                             std::uint16_t module) const noexcept
{
    if (ability)
    {
        if (const auto it = m_abilities.find(ability); it != m_abilities.end())
        {
            return it->second;
        }
    }
    if (module)
    {
        if (const auto it = m_modules.find(module); it != m_modules.end())
        {
            return it->second;
        }
    }
    return {};
}
} // namespace runtime
