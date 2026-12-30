#include "engine/media/sprite_extensions.h"

#include "engine/assets/pack_archive.h"
#include "engine/core/json/json.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/string_map.h"
#include "engine/media/image_decode.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
struct SpriteRule
{
    std::optional<int> section, encounter, action, pose, actor_state;
    std::optional<SpriteJointKey> present;
    psx::SpriteLayer layer = psx::SpriteLayer::Front;
    bool suppress = false;
    bool step_clock = false;
    std::uint32_t ticks = 1U;
    std::uint32_t frames = 1U;
};

namespace
{

constexpr std::size_t kCellBytes = 5UZ;
constexpr std::size_t kCellSizeOffset = 0UZ;
constexpr std::size_t kCellXOffset = 1UZ;
constexpr std::size_t kCellYOffset = 2UZ;
constexpr std::size_t kCellUOffset = 3UZ;
constexpr std::size_t kCellVOffset = 4UZ;
constexpr std::uint8_t kMaxJointSize = 15U;
// UV endpoints share the signed vertex representation of the PS1 submission path.
constexpr std::uint16_t kMaxTileDim = INT16_MAX;
constexpr int kCompositionSchema = 2;
constexpr int kFourX = 4;

[[nodiscard]] bool IsSafeRelativePath(std::string_view path) noexcept
{
    if (path.empty() || path.front() == '/' || path.front() == '\\' ||
        path.find('\\') != std::string_view::npos || path.find('\0') != std::string_view::npos)
    {
        return false;
    }
    std::size_t start = 0UZ;
    while (start <= path.size())
    {
        const std::size_t slash = path.find('/', start);
        const std::string_view segment = slash == std::string_view::npos
                                             ? path.substr(start)
                                             : path.substr(start, slash - start);
        if (segment.empty() || segment == "." || segment == ".." || segment.contains(':'))
        {
            return false;
        }
        if (slash == std::string_view::npos)
        {
            break;
        }
        start = slash + 1UZ;
    }
    return true;
}

[[nodiscard]] std::optional<int> ReadIntRange(const core::json::Value& val, int min_v,
                                              int max_v) noexcept
{
    const auto num = val.AsI64();
    if (!num.has_value() || *num < min_v || *num > max_v)
    {
        return std::nullopt;
    }
    return static_cast<int>(*num);
}

[[nodiscard]] std::optional<SpriteJointKey> ParseJoint(const core::json::Value& val) noexcept
{
    if (!val.IsObject())
    {
        return std::nullopt;
    }
    const auto* u_val = val.Find("u");
    const auto* v_val = val.Find("v");
    const auto* size_val = val.Find("size");
    if (!u_val || !v_val || !size_val)
    {
        return std::nullopt;
    }
    const auto u = ReadIntRange(*u_val, 0, UINT8_MAX);
    const auto v = ReadIntRange(*v_val, 0, UINT8_MAX);
    const auto size = ReadIntRange(*size_val, 0, kMaxJointSize);
    if (!u || !v || !size)
    {
        return std::nullopt;
    }
    return SpriteJointKey{static_cast<std::uint8_t>(*u), static_cast<std::uint8_t>(*v),
                          static_cast<std::uint8_t>(*size)};
}

[[nodiscard]] std::uint8_t ParseSide(std::string_view side) noexcept
{
    if (side == "front")
    {
        return kSpriteSideFront;
    }
    if (side == "back")
    {
        return kSpriteSideBack;
    }
    return kSpriteSideUnspecified;
}

[[nodiscard]] std::optional<SpriteExtensionTileDef> ParseTile(const core::json::Value& item)
{
    if (!item.IsObject())
    {
        return std::nullopt;
    }
    const auto* id_val = item.Find("id");
    const auto* joint_val = item.Find("parent_joint");
    const auto* rel_x_val = item.Find("rel_x");
    const auto* rel_y_val = item.Find("rel_y");
    const auto* w_val = item.Find("w");
    const auto* h_val = item.Find("h");
    const auto* f1_val = item.Find("file_1x");
    const auto* f4_val = item.Find("file_4x");
    if (!id_val || !joint_val || !rel_x_val || !rel_y_val || !w_val || !h_val || !f1_val || !f4_val)
    {
        return std::nullopt;
    }
    const auto id = id_val->AsString();
    const auto joint = ParseJoint(*joint_val);
    const auto rel_x = ReadIntRange(*rel_x_val, std::numeric_limits<std::int16_t>::min(),
                                    std::numeric_limits<std::int16_t>::max());
    const auto rel_y = ReadIntRange(*rel_y_val, std::numeric_limits<std::int16_t>::min(),
                                    std::numeric_limits<std::int16_t>::max());
    const auto w = ReadIntRange(*w_val, 1, kMaxTileDim);
    const auto h = ReadIntRange(*h_val, 1, kMaxTileDim);
    const auto f1 = f1_val->AsString();
    const auto f4 = f4_val->AsString();
    if (!id || id->empty() || !joint || !rel_x || !rel_y || !w || !h || !f1 || !f4 ||
        !IsSafeRelativePath(*f1) || !IsSafeRelativePath(*f4))
    {
        return std::nullopt;
    }
    std::optional<SpriteJointKey> unless_present;
    if (const auto* unless_val = item.Find("unless_present"); unless_val && !unless_val->IsNull())
    {
        unless_present = ParseJoint(*unless_val);
        if (!unless_present)
        {
            return std::nullopt;
        }
    }
    SpriteExtensionTileDef def{};
    if (const auto* palette = item.Find("palette"))
    {
        def.indexed = palette->AsString() == "parent";
    }
    def.name = std::string(*id);
    def.parent_joint = *joint;
    def.unless_present = unless_present;
    def.rel_x = static_cast<std::int16_t>(*rel_x);
    def.rel_y = static_cast<std::int16_t>(*rel_y);
    def.w = static_cast<std::uint16_t>(*w);
    def.h = static_cast<std::uint16_t>(*h);
    def.file_1x = std::string(*f1);
    def.file_4x = std::string(*f4);
    if (const auto* stance_val = item.Find("stance"); stance_val && stance_val->IsString())
    {
        def.stance = std::string(*stance_val->AsString());
    }
    if (const auto* side_val = item.Find("side"); side_val && side_val->IsString())
    {
        def.side = ParseSide(*side_val->AsString());
    }
    return def;
}

using Json = core::json::Value;

// Unknown fields belong to the author. Duplicate keys would give predicates two meanings.
bool UniqueFields(const Json& value)
{
    const auto* object = value.AsObject();
    if (!object)
    {
        return false;
    }
    core::memory::StringSet keys;
    for (const auto& field : *object)
    {
        if (!keys.emplace(field.first).second)
        {
            return false;
        }
    }
    return true;
}

std::string_view Text(const Json& item, std::string_view key)
{
    const auto* field = item.Find(key);
    return field ? field->AsString().value_or("") : "";
}

int Number(const Json& item, std::string_view key, int low, int high, int fallback)
{
    const auto* field = item.Find(key);
    return field ? ReadIntRange(*field, low, high).value_or(low - 1) : fallback;
}

bool ParseWhen(const Json& when, SpriteRule& rule, SpriteExtensionTileDef& tile)
{
    if (!UniqueFields(when))
    {
        return false;
    }
    const auto read = [&](std::string_view key, std::optional<int>& out, int maximum)
    {
        const auto* value = when.Find(key);
        if (!value)
        {
            return true;
        }
        out = ReadIntRange(*value, 0, maximum);
        return out.has_value();
    };
    const auto joint = [&](std::string_view key, std::optional<SpriteJointKey>& out)
    {
        const auto* value = when.Find(key);
        if (!value)
        {
            return true;
        }
        out = ParseJoint(*value);
        return UniqueFields(*value) && out.has_value();
    };
    return read("section", rule.section, UINT16_MAX) &&
           read("encounter", rule.encounter, UINT16_MAX) &&
           read("action", rule.action, UINT8_MAX) && read("pose", rule.pose, UINT16_MAX) &&
           read("actor_state", rule.actor_state, UINT8_MAX) && joint("present", rule.present) &&
           joint("absent", tile.unless_present);
}

bool ParseArt(const Json& frame, SpriteExtensionTileDef& tile)
{
    tile.file_1x = Text(frame, "file_1x");
    tile.file_4x = Text(frame, "file_4x");
    return IsSafeRelativePath(tile.file_1x) &&
           (!frame.Find("file_4x") || IsSafeRelativePath(tile.file_4x));
}

bool ParseRule(const Json& item, SpriteExtensionPack& pack)
{
    const auto id = Text(item, "id");
    const auto op = Text(item, "op");
    const auto* parent = item.Find("parent_joint");
    if (id.empty() || !parent || !UniqueFields(*parent))
    {
        return false;
    }
    const auto joint = ParseJoint(*parent);
    if (!joint)
    {
        return false;
    }
    SpriteExtensionTileDef tile{};
    auto rule = std::make_shared<SpriteRule>();
    tile.rule = rule;
    tile.name = id;
    tile.parent_joint = *joint;
    if (const auto* when = item.Find("when"); when && !ParseWhen(*when, *rule, tile))
    {
        return false;
    }
    if (op == "suppress")
    {
        if (!UniqueFields(item) || item.Find("file_1x") || item.Find("file_4x") ||
            item.Find("frames") || item.Find("layer"))
        {
            return false;
        }
        rule->suppress = true;
        pack.tiles.push_back(std::move(tile));
        return true;
    }
    if ((op != "attach" && op != "replace" && op != "animate") || !UniqueFields(item))
    {
        return false;
    }
    const auto layer = Text(item, "layer");
    if (op == "replace" && item.Find("layer"))
    {
        return false;
    }
    if (op == "replace" || (op == "animate" && layer == "replace"))
    {
        rule->layer = psx::SpriteLayer::Replace;
    }
    else if (layer == "behind")
    {
        rule->layer = psx::SpriteLayer::Behind;
    }
    else if (layer == "overlay")
    {
        rule->layer = psx::SpriteLayer::Overlay;
    }
    else if (item.Find("layer") && layer != "front")
    {
        return false;
    }
    tile.side = ParseSide(Text(item, "side"));
    tile.indexed = Text(item, "palette") == "parent";
    if ((item.Find("side") && !tile.side) || (item.Find("palette") && !tile.indexed))
    {
        return false;
    }
    constexpr int kMaxOffset = INT16_MAX;
    const int dx = Number(item, "rel_x", -kMaxOffset, kMaxOffset, 0);
    const int dy = Number(item, "rel_y", -kMaxOffset, kMaxOffset, 0);
    const int w = Number(item, "w", 1, kMaxTileDim, 0);
    const int h = Number(item, "h", 1, kMaxTileDim, 0);
    if (dx < -kMaxOffset || dy < -kMaxOffset || !w || !h)
    {
        return false;
    }
    tile.rel_x = static_cast<std::int16_t>(dx);
    tile.rel_y = static_cast<std::int16_t>(dy);
    tile.w = static_cast<std::uint16_t>(w);
    tile.h = static_cast<std::uint16_t>(h);
    if (op != "animate")
    {
        if (item.Find("frames") || item.Find("clock") || item.Find("ticks") ||
            !ParseArt(item, tile))
        {
            return false;
        }
        pack.tiles.push_back(std::move(tile));
        return true;
    }
    const auto* seq = item.Find("frames");
    const auto* frames = seq ? seq->AsArray() : nullptr;
    const int ticks = Number(item, "ticks", 1, UINT16_MAX, 1);
    rule->step_clock = Text(item, "clock") == "step";
    if (!frames || frames->size() < 2 || frames->size() > UINT32_MAX || !ticks ||
        item.Find("file_1x") || item.Find("file_4x") ||
        (item.Find("clock") && !rule->step_clock && Text(item, "clock") != "guest"))
    {
        return false;
    }
    rule->ticks = static_cast<std::uint32_t>(ticks);
    rule->frames = static_cast<std::uint32_t>(frames->size());
    for (const auto& frame : *frames)
    {
        if (!UniqueFields(frame) || !ParseArt(frame, tile))
        {
            return false;
        }
        pack.tiles.push_back(tile);
    }
    return true;
}

[[nodiscard]] std::size_t FindJointIndex(std::span<const std::uint8_t> cells,
                                         SpriteJointKey key) noexcept
{
    for (std::size_t i = 0UZ; i + kCellBytes <= cells.size(); i += kCellBytes)
    {
        if (cells[i + kCellSizeOffset] == key.size && cells[i + kCellUOffset] == key.u &&
            cells[i + kCellVOffset] == key.v)
        {
            return i;
        }
    }
    return cells.size();
}

[[nodiscard]] bool SameMatchSlot(const SpriteExtensionTileDef& a,
                                 const SpriteExtensionTileDef& b) noexcept
{
    return a.parent_joint == b.parent_joint && a.unless_present == b.unless_present &&
           a.side == b.side;
}

[[nodiscard]] std::optional<SpriteExtensionPixels> DecodePackImage(const PackArchive& archive,
                                                                   std::string_view path,
                                                                   int expected_w, int expected_h,
                                                                   int scale)
{
    if (expected_w <= 0 || expected_h <= 0 ||
        static_cast<std::uint64_t>(expected_w) * static_cast<std::uint64_t>(expected_h) >
            SIZE_MAX / sizeof(std::uint32_t))
    {
        return std::nullopt;
    }
    const std::size_t pixel_count =
        static_cast<std::size_t>(expected_w) * static_cast<std::size_t>(expected_h);
    const auto encoded = archive.ReadAll(path, SIZE_MAX);
    if (!encoded || encoded->empty())
    {
        return std::nullopt;
    }
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(encoded->data()), encoded->size());
    const auto decoded = platform::media::DecodeRgba(bytes, {.max_width = expected_w,
                                                             .max_height = expected_h,
                                                             .max_pixels = pixel_count,
                                                             .max_workbuf_bytes = SIZE_MAX});
    if (!decoded || decoded->width != expected_w || decoded->height != expected_h)
    {
        core::Log::Warn("disc", "Sprite extension '{}' has unexpected dimensions (expected {}x{})",
                        path, expected_w, expected_h);
        return std::nullopt;
    }
    if (decoded->rgba.size() != pixel_count * 4UZ)
    {
        return std::nullopt;
    }
    SpriteExtensionPixels out{
        .width = expected_w,
        .height = expected_h,
        .scale = scale,
        .rgba = std::vector<std::uint32_t>(pixel_count),
    };
    for (std::size_t i = 0UZ; i < pixel_count; ++i)
    {
        const std::size_t base = i * 4UZ;
        const std::uint8_t a = decoded->rgba[base + 3UZ];
        if (a == 0U)
        {
            out.rgba[i] = 0U;
            continue;
        }
        std::uint32_t word = 0U;
        std::memcpy(&word, decoded->rgba.data() + base, sizeof(word));
        out.rgba[i] = word;
    }
    return out;
}

} // namespace

std::optional<SpriteExtensionPack> ParseSpriteExtensionsJson(std::string_view json_text,
                                                             std::string_view pack_name)
{
    const auto parsed = core::json::Parse(json_text);
    if (!parsed || !parsed->IsObject())
    {
        return std::nullopt;
    }
    const auto* schema_val = parsed->Find("schema");
    const auto* areas_val = parsed->Find("areas");
    const bool compose = schema_val && schema_val->AsI64() == kCompositionSchema;
    if (compose && !UniqueFields(*parsed))
    {
        return std::nullopt;
    }
    const auto* tiles_val = parsed->Find(compose ? "rules" : "tiles");
    if (!schema_val || !areas_val || !tiles_val)
    {
        return std::nullopt;
    }
    const auto schema = ReadIntRange(*schema_val, 1, kCompositionSchema);
    const auto* areas_arr = areas_val->AsArray();
    const auto* tiles_arr = tiles_val->AsArray();
    if (!schema || !areas_arr || areas_arr->empty() || !tiles_arr || tiles_arr->empty())
    {
        return std::nullopt;
    }
    SpriteExtensionPack pack{};
    pack.name = std::string(pack_name);
    pack.areas.reserve(areas_arr->size());
    for (const auto& area_val : *areas_arr)
    {
        const auto area = ReadIntRange(area_val, 0, UINT16_MAX);
        if (!area)
        {
            return std::nullopt;
        }
        pack.areas.push_back(static_cast<std::uint16_t>(*area));
    }
    core::memory::StringSet names;
    pack.tiles.reserve(tiles_arr->size());
    for (const auto& tile_val : *tiles_arr)
    {
        if (compose)
        {
            if (!ParseRule(tile_val, pack) || !names.emplace(pack.tiles.back().name).second)
            {
                return std::nullopt;
            }
            continue;
        }
        auto tile = ParseTile(tile_val);
        if (!tile)
        {
            return std::nullopt;
        }
        pack.tiles.push_back(std::move(*tile));
    }
    return pack;
}

std::size_t MatchSpriteExtensionTiles(std::span<const SpriteExtensionTileDef> defs,
                                      std::span<const std::uint8_t> active_cells,
                                      std::size_t origin_index,
                                      std::span<psx::SpriteExtensionTile> out,
                                      std::uint8_t* covered_sides) noexcept
{
    if (covered_sides != nullptr)
    {
        *covered_sides = 0U;
    }
    if (defs.empty() || origin_index > active_cells.size() ||
        active_cells.size() - origin_index < kCellBytes || out.empty())
    {
        return 0UZ;
    }

    struct Candidate
    {
        std::size_t def_idx = 0UZ;
        std::size_t cell_idx = 0UZ;
        bool ambiguous = false;
    };

    std::vector<Candidate> candidates(defs.size());
    std::size_t candidate_count = 0UZ;
    for (std::size_t i = 0UZ; i < defs.size() && candidate_count < candidates.size(); ++i)
    {
        const auto& def = defs[i];
        const std::size_t at = FindJointIndex(active_cells, def.parent_joint);
        if (at == active_cells.size())
        {
            continue;
        }
        if (def.unless_present.has_value() &&
            FindJointIndex(active_cells, *def.unless_present) != active_cells.size())
        {
            continue;
        }
        candidates[candidate_count++] = {.def_idx = i, .cell_idx = at};
    }
    if (candidate_count == 0UZ)
    {
        return 0UZ;
    }
    // Mark slots matched by more than one tile (for example open_back and bent_back sharing
    // one back hinge). Unambiguous peers confirm the active stance for the pose.
    for (std::size_t i = 0UZ; i < candidate_count; ++i)
    {
        for (std::size_t j = i + 1UZ; j < candidate_count; ++j)
        {
            if (SameMatchSlot(defs[candidates[i].def_idx], defs[candidates[j].def_idx]))
            {
                candidates[i].ambiguous = true;
                candidates[j].ambiguous = true;
            }
        }
    }
    const auto stance_confirmed = [&](std::string_view stance) noexcept
    {
        if (stance.empty())
        {
            return false;
        }
        for (std::size_t i = 0UZ; i < candidate_count; ++i)
        {
            if (!candidates[i].ambiguous && defs[candidates[i].def_idx].stance == stance)
            {
                return true;
            }
        }
        return false;
    };
    const int origin_x = static_cast<std::int8_t>(active_cells[origin_index + kCellXOffset]);
    const int origin_y = static_cast<std::int8_t>(active_cells[origin_index + kCellYOffset]);
    std::vector<bool> emitted(candidate_count);
    std::size_t count = 0UZ;
    for (std::size_t i = 0UZ; i < candidate_count && count < out.size(); ++i)
    {
        if (emitted[i])
        {
            continue;
        }
        std::size_t chosen = i;
        if (candidates[i].ambiguous)
        {
            bool found_confirmed = stance_confirmed(defs[candidates[i].def_idx].stance);
            for (std::size_t j = i + 1UZ; j < candidate_count; ++j)
            {
                if (!SameMatchSlot(defs[candidates[i].def_idx], defs[candidates[j].def_idx]))
                {
                    continue;
                }
                emitted[j] = true;
                if (!found_confirmed && stance_confirmed(defs[candidates[j].def_idx].stance))
                {
                    chosen = j;
                    found_confirmed = true;
                }
            }
        }
        emitted[i] = true;
        const auto& def = defs[candidates[chosen].def_idx];
        const std::size_t at = candidates[chosen].cell_idx;
        const int joint_dx = static_cast<std::int8_t>(active_cells[at + kCellXOffset]) - origin_x;
        const int joint_dy = static_cast<std::int8_t>(active_cells[at + kCellYOffset]) - origin_y;
        out[count++] = {
            .id = def.id,
            .rel_x = static_cast<std::int16_t>(joint_dx + def.rel_x),
            .rel_y = static_cast<std::int16_t>(joint_dy + def.rel_y),
            .w = def.w,
            .h = def.h,
            .side = def.side,
            .indexed = def.indexed,
        };
        if (covered_sides != nullptr)
        {
            *covered_sides |= def.side;
        }
    }
    return count;
}

void SpriteExtensionRegistry::Clear() noexcept
{
    m_packs.clear();
    m_defs.clear();
    m_by_area.clear();
    m_next_id = 1U;
    ++m_revision;
}

void SpriteExtensionRegistry::MountArchive(const std::shared_ptr<const PackArchive>& archive)
{
    if (!archive)
    {
        return;
    }
    bool changed = false;
    for (const std::string_view file : archive->Files())
    {
        if (!file.starts_with(kSpriteExtensionsPrefix) ||
            !file.ends_with(kSpriteExtensionsFilename))
        {
            continue;
        }
        const std::string_view rest = file.substr(kSpriteExtensionsPrefix.size());
        const std::size_t slash = rest.find('/');
        if (slash == std::string_view::npos || slash == 0UZ ||
            rest.substr(slash + 1UZ) != kSpriteExtensionsFilename)
        {
            continue;
        }
        const std::string_view pack_name = rest.substr(0UZ, slash);
        const auto bytes = archive->ReadAll(file, SIZE_MAX);
        if (!bytes || bytes->empty())
        {
            continue;
        }
        const std::string_view json_text(reinterpret_cast<const char*>(bytes->data()),
                                         bytes->size());
        auto parsed = ParseSpriteExtensionsJson(json_text, pack_name);
        if (!parsed)
        {
            core::Log::Warn("disc", "Skipped invalid sprite extensions manifest '{}'", file);
            continue;
        }
        // Suppression and art form a single transaction. Broken replacement art must never
        // remove a retail cell, even when the optional higher resolution asset is missing.
        if (std::ranges::any_of(parsed->tiles,
                                [&](const auto& tile)
                                {
                                    return tile.rule && !tile.rule->suppress &&
                                           !DecodePackImage(*archive, tile.file_1x, tile.w, tile.h,
                                                            1);
                                }))
        {
            core::Log::Warn("disc", "Skipped incomplete sprite composition '{}'", file);
            continue;
        }
        std::ranges::sort(parsed->areas);
        auto duplicates = std::ranges::unique(parsed->areas);
        parsed->areas.erase(duplicates.begin(), duplicates.end());
        for (auto& tile : parsed->tiles)
        {
            tile.archive = archive;
        }
        // Later packs with the same directory name override earlier definitions.
        const auto existing = std::ranges::find_if(m_packs, [&](const SpriteExtensionPack& p)
                                                   { return p.name == pack_name; });
        if (existing != m_packs.end())
        {
            *existing = std::move(*parsed);
        }
        else
        {
            m_packs.push_back(std::move(*parsed));
        }
        changed = true;
    }
    if (changed)
    {
        RebuildIndex();
    }
}

void SpriteExtensionRegistry::RebuildIndex()
{
    m_defs.clear();
    m_by_area.clear();
    m_next_id = 1U;
    for (auto& pack : m_packs)
    {
        for (auto& tile : pack.tiles)
        {
            tile.id = m_next_id++;
            m_defs.push_back(tile);
            if (tile.rule)
            {
                continue;
            }
            for (const std::uint16_t area : pack.areas)
            {
                auto it = std::ranges::find_if(m_by_area, [area](const auto& entry)
                                               { return entry.first == area; });
                if (it == m_by_area.end())
                {
                    m_by_area.emplace_back(area, std::vector<SpriteExtensionTileDef>{});
                    it = std::prev(m_by_area.end());
                }
                it->second.push_back(tile);
            }
        }
    }
    ++m_revision;
}

std::size_t SpriteExtensionRegistry::Match(std::uint16_t area,
                                           std::span<const std::uint8_t> active_cells,
                                           std::size_t origin_index,
                                           std::span<psx::SpriteExtensionTile> out,
                                           std::uint8_t* covered_sides) const noexcept
{
    if (covered_sides != nullptr)
    {
        *covered_sides = 0U;
    }
    const auto it =
        std::ranges::find_if(m_by_area, [area](const auto& entry) { return entry.first == area; });
    if (it == m_by_area.end())
    {
        return 0UZ;
    }
    return MatchSpriteExtensionTiles(it->second, active_cells, origin_index, out, covered_sides);
}

psx::SpriteComposition SpriteExtensionRegistry::Compose(const psx::SpriteState& state,
                                                        const psx::SpriteCell& cell) const noexcept
{
    psx::SpriteComposition result{};
    if (!state.active)
    {
        return result;
    }
    for (const auto& pack : m_packs)
    {
        if (!pack.tiles.front().rule || !std::ranges::binary_search(pack.areas, state.area))
        {
            continue;
        }
        for (std::size_t at = 0; at < pack.tiles.size();)
        {
            const auto& tile = pack.tiles[at];
            const auto& rule = *tile.rule;
            at += rule.frames;
            const auto& key = tile.parent_joint;
            const bool matches = cell.u == key.u && cell.v == key.v &&
                                 cell.w == 8 * (1 + key.size % 4) &&
                                 cell.h == 8 * (1 + key.size / 4);
            if ((!matches && !tile.side) || (rule.section && *rule.section != state.section) ||
                (rule.pose && *rule.pose != state.pose) ||
                (rule.action && *rule.action != state.action) ||
                (rule.actor_state && *rule.actor_state != state.actor_state) ||
                (rule.encounter && *rule.encounter != state.encounter) ||
                (rule.present &&
                 FindJointIndex(state.cells, *rule.present) == state.cells.size()) ||
                (tile.unless_present &&
                 (state.cells.empty() ||
                  FindJointIndex(state.cells, *tile.unless_present) != state.cells.size())))
            {
                continue;
            }
            if (tile.side && (matches || FindJointIndex(state.cells, key) != state.cells.size()))
            {
                result.covered_sides |= tile.side;
            }
            if (!matches)
            {
                continue;
            }
            if (rule.suppress)
            {
                result.suppress = true;
                continue;
            }
            const auto clock = rule.step_clock ? state.step_tick : state.tick;
            const auto frame = (clock / rule.ticks) % rule.frames;
            result.tiles.push_back({.id = tile.id + frame,
                                    .rel_x = tile.rel_x,
                                    .rel_y = tile.rel_y,
                                    .w = tile.w,
                                    .h = tile.h,
                                    .side = tile.side,
                                    .layer = rule.layer,
                                    .indexed = tile.indexed});
            result.suppress |= rule.layer == psx::SpriteLayer::Replace;
        }
    }
    return result;
}

std::optional<SpriteExtensionPixels> SpriteExtensionRegistry::Decode(std::uint32_t id,
                                                                     bool prefer_4x) const
{
    if (id == 0U || id > m_defs.size())
    {
        return std::nullopt;
    }
    const auto& def = m_defs[id - 1U];
    if (!def.archive || def.file_1x.empty())
    {
        return std::nullopt;
    }
    if (prefer_4x && !def.file_4x.empty())
    {
        if (auto hi =
                DecodePackImage(*def.archive, def.file_4x, def.w * kFourX, def.h * kFourX, kFourX))
        {
            return hi;
        }
    }
    return DecodePackImage(*def.archive, def.file_1x, def.w, def.h, 1);
}

} // namespace runtime
