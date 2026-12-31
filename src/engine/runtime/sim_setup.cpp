#include "engine/runtime/sim_setup.h"

#include "engine/core/text/strings.h"
#include <toml++/toml.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace runtime
{
namespace
{

void ReadIntField(const toml::table& table, const char* key, std::int32_t& dst)
{
    if (const auto val = table[key].value<std::int64_t>())
    {
        dst = static_cast<std::int32_t>(*val);
    }
}

void ReadStringField(const toml::table& table, const char* key, std::string& dst)
{
    if (const auto val = table[key].value<std::string>())
    {
        dst = core::LowerAscii(*val);
    }
}

void ReadPartyField(const toml::table& table, std::vector<std::uint8_t>& out)
{
    out.clear();
    if (const auto* arr = table["party"].as_array())
    {
        for (const toml::node& item : *arr)
        {
            if (const auto id = item.value<std::int64_t>())
            {
                out.push_back(static_cast<std::uint8_t>(*id));
            }
        }
    }
    else if (const auto lead = table["lead"].value<std::int64_t>())
    {
        out.push_back(static_cast<std::uint8_t>(*lead));
    }
}

bool ReadBattlePreview(const toml::table& table, BattlePreview& preview)
{
    const bool module = table.contains("preview_bmagic");
    const bool scripted = table.contains("preview_encounter");
    const auto read = [&](const char* key)
    { return table[key].is_integer() ? table[key].value_or(-1) : -1; };
    const int id = read(module ? "preview_bmagic" : "preview_ability");
    const auto caster = table["preview_caster"].value<std::string_view>();
    const auto loop = table["preview_loop"];
    const auto count =
        (scripted ? 2U : 3U) + table.contains("preview_caster") + table.contains("preview_loop");
    if (table.size() != count || id < (module ? 1 : 0) || (loop && !loop.is_boolean()) ||
        (table.contains("preview_caster") && !caster))
    {
        return false;
    }
    const auto it = std::ranges::find_if(
        kPreviewCasters, [&](std::string_view name)
        { return core::LowerAscii(name) == core::LowerAscii(caster.value_or("Ryu")); });
    if (it == kPreviewCasters.end())
    {
        return false;
    }
    preview.caster = static_cast<PreviewCaster>(it - kPreviewCasters.begin());
    preview.loop = loop.value_or(false);
    (module ? preview.bmagic : preview.ability) = id;
    if (scripted)
    {
        preview.encounter = read("preview_encounter");
        return preview.encounter > 0;
    }
    preview.area = read("preview_area");
    preview.formation = read("preview_formation");
    return preview.area >= 0 && preview.formation >= 0;
}

} // namespace

bool SimSetup::Active() const noexcept
{
    return battle_preview.ability >= 0 || battle_preview.bmagic > 0 || preview_bmagic > 0 ||
           preview_aura >= 0 || preview_ability > 0 || area >= 0 || preview_area >= 0 ||
           preview_encounter > 0 || preview_room > 0 || scenario >= 0 || battle_group >= 0 ||
           magic >= 0 || menu >= 0 || level >= 0 || zenny >= 0 || !party.empty() ||
           !inventory.empty() || !counters.empty() || !video_mode.empty() || has_rng_seed;
}

bool LoadSimSetupTOML(const std::filesystem::path& path, SimSetup& out, std::string& error)
{
    error.clear();
    out = SimSetup{};
    const toml::parse_result parsed = toml::parse_file(path.string());
    if (!parsed)
    {
        error = std::string(parsed.error().description());
        return false;
    }
    const toml::table& table = parsed.table();
    if (table.contains("preview_caster") || table.contains("preview_loop") ||
        table.contains("preview_formation") ||
        (table.contains("preview_encounter") &&
         (table.contains("preview_ability") || table.contains("preview_bmagic"))))
    {
        BattlePreview preview;
        if (!ReadBattlePreview(table, preview))
        {
            error =
                "A battle preview needs one ability or module and an encounter or area formation";
            return false;
        }
        out.battle_preview = preview;
        return true;
    }
    for (const char* key : {"preview_ability", "preview_aura", "preview_bmagic"})
    {
        if (!table.contains(key))
        {
            continue;
        }
        const auto id = table[key].value<std::int32_t>();
        const bool aura = table.contains("preview_aura");
        if (table.size() != 1 || !table[key].is_integer() || !id || *id < (aura ? 0 : 1))
        {
            error = "Specify one preview ability, aura or battle effect by integer ID";
            return false;
        }
        if (table.contains("preview_bmagic"))
        {
            out.preview_bmagic = *id;
        }
        else
        {
            (aura ? out.preview_aura : out.preview_ability) = *id;
        }
        return true;
    }
    if (table.contains("preview_room"))
    {
        const auto room = table["preview_room"].value<std::int32_t>();
        if (table.size() != 1 || !table["preview_room"].is_integer() || !room || *room < 1 ||
            *room > SimSetup::kLastPreviewRoom)
        {
            error = "preview_room requires a single built-in room ID";
            return false;
        }
        out.preview_room = *room;
        return true;
    }
    const bool verify = table.contains("check_encounter") || table.contains("check_area");
    const bool fight = table.contains("preview_encounter") || table.contains("check_encounter");
    if (verify || fight || table.contains("preview_area"))
    {
        const auto key = verify ? (fight ? "check_encounter" : "check_area")
                                : (fight ? "preview_encounter" : "preview_area");
        const auto id = table[key].value<std::int32_t>();
        const bool has_resolve = fight && !verify && table.contains("resolve_battle");
        const auto resolve_val = has_resolve ? table["resolve_battle"].value<bool>() : std::nullopt;
        const std::size_t expected_size = has_resolve ? 2U : 1U;
        if (table.size() != expected_size || !table[key].is_integer() || !id ||
            *id < (fight ? 1 : 0) || (has_resolve && !resolve_val))
        {
            error = std::string(key) + " requires a single valid catalog index";
            return false;
        }
        out.verify_preview = verify;
        out.resolve_battle = resolve_val.value_or(false);
        (fight ? out.preview_encounter : out.preview_area) = *id;
        return true;
    }
    ReadIntField(table, "area", out.area);
    ReadIntField(table, "area_x", out.area_x);
    ReadIntField(table, "area_y", out.area_y);
    ReadIntField(table, "area_facing", out.area_facing);
    ReadIntField(table, "scenario", out.scenario);
    ReadIntField(table, "battle_group", out.battle_group);
    ReadIntField(table, "magic", out.magic);
    ReadIntField(table, "menu", out.menu);
    ReadIntField(table, "level", out.level);
    ReadIntField(table, "zenny", out.zenny);
    ReadPartyField(table, out.party);
    ReadStringField(table, "inventory", out.inventory);
    ReadStringField(table, "counters", out.counters);
    ReadStringField(table, "video_mode", out.video_mode);
    if (const auto seed = table["rng_seed"].value<std::int64_t>())
    {
        out.rng_seed = static_cast<std::uint32_t>(*seed);
        out.has_rng_seed = true;
    }
    return true;
}

}
