#include "engine/runtime/sim_setup.h"

#include "engine/core/text/strings.h"
#include <toml++/toml.hpp>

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

} // namespace

bool SimSetup::Active() const noexcept
{
    return preview_bmagic > 0 || preview_aura >= 0 || preview_ability > 0 || area >= 0 ||
           preview_area >= 0 || preview_encounter > 0 || preview_room > 0 || scenario >= 0 ||
           battle_group >= 0 || magic >= 0 || menu >= 0 || level >= 0 || zenny >= 0 ||
           !party.empty() || !inventory.empty() || !counters.empty() || !video_mode.empty() ||
           has_rng_seed;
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
        if (table.size() != 1 || !table[key].is_integer() || !id || *id < (fight ? 1 : 0))
        {
            error = std::string(key) + " requires a single valid catalog index";
            return false;
        }
        out.verify_preview = verify;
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
