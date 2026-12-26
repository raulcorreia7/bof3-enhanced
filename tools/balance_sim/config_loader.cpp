#include "config_loader.h"

#include <toml++/toml.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace balance_sim
{
namespace
{

int ReadInt(const toml::table& tbl, const char* key, int fallback)
{
    return static_cast<int>(tbl[key].value_or<std::int64_t>(fallback));
}

double ReadDouble(const toml::table& tbl, const char* key, double fallback)
{
    if (const auto d = tbl[key].value<double>())
    {
        return *d;
    }
    if (const auto i = tbl[key].value<std::int64_t>())
    {
        return static_cast<double>(*i);
    }
    return fallback;
}

std::string ReadString(const toml::table& tbl, const char* key, const char* fallback = "")
{
    return tbl[key].value_or(std::string(fallback));
}

bool ReadBool(const toml::table& tbl, const char* key, bool fallback = false)
{
    return tbl[key].value_or(fallback);
}

std::vector<int> ReadIntArray(const toml::table& tbl, const char* key)
{
    std::vector<int> result;
    if (const auto* arr = tbl[key].as_array())
    {
        result.reserve(arr->size());
        for (const auto& item : *arr)
        {
            if (const auto v = item.value<std::int64_t>())
            {
                result.push_back(static_cast<int>(*v));
            }
        }
    }
    return result;
}

std::vector<std::string> ReadStringArray(const toml::table& tbl, const char* key)
{
    std::vector<std::string> result;
    if (const auto* arr = tbl[key].as_array())
    {
        result.reserve(arr->size());
        for (const auto& item : *arr)
        {
            if (const auto v = item.value<std::string>())
            {
                result.push_back(*v);
            }
        }
    }
    return result;
}

void LoadTargets(const toml::table& root, TargetBands& targets)
{
    const auto* tbl = root["targets"].as_table();
    if (tbl == nullptr)
    {
        return;
    }
    targets.balanced_edge_min_pct = ReadDouble(*tbl, "balanced_edge_min_pct", 6.0);
    targets.balanced_edge_max_pct = ReadDouble(*tbl, "balanced_edge_max_pct", 16.0);
    targets.modern_min_ttd = ReadDouble(*tbl, "modern_min_ttd", 4.0);
    targets.hardcore_min_ttd = ReadDouble(*tbl, "hardcore_min_ttd", 2.2);
    targets.min_heal_pct = ReadDouble(*tbl, "min_heal_pct", 35.0);
    targets.min_dragon_uptime_turns = ReadInt(*tbl, "min_dragon_uptime_turns", 4);
    targets.target_htk_normal = ReadDouble(*tbl, "target_htk_normal", 3.0);
    targets.target_htk_boss = ReadDouble(*tbl, "target_htk_boss", 14.0);
    targets.normal_htk_min = ReadDouble(*tbl, "normal_htk_min", 1.5);
    targets.normal_htk_max = ReadDouble(*tbl, "normal_htk_max", 3.2);
    targets.miniboss_htk_min = ReadDouble(*tbl, "miniboss_htk_min", 4.5);
    targets.miniboss_htk_max = ReadDouble(*tbl, "miniboss_htk_max", 9.5);
    targets.boss_htk_min = ReadDouble(*tbl, "boss_htk_min", 9.0);
    targets.boss_htk_max = ReadDouble(*tbl, "boss_htk_max", 18.0);
    targets.max_boss_regen_ratio = ReadDouble(*tbl, "max_boss_regen_ratio", 0.35);
}

void LoadSweep(const toml::table& root, SweepConfig& sweep)
{
    const auto* tbl = root["sweep"].as_table();
    if (tbl == nullptr)
    {
        return;
    }
    sweep.levels = ReadIntArray(*tbl, "levels");
    sweep.growth_checkpoints = ReadIntArray(*tbl, "growth_checkpoints");
    sweep.presets = ReadStringArray(*tbl, "presets");
    sweep.curves = ReadStringArray(*tbl, "curves");
    sweep.dragon_trials = ReadIntArray(*tbl, "dragon_trials");
    sweep.boss_modes = ReadStringArray(*tbl, "boss_modes");
    sweep.stat_sliders = ReadIntArray(*tbl, "stat_sliders");
    sweep.rng_modes = ReadStringArray(*tbl, "rng_modes");
    sweep.pack_sizes = ReadIntArray(*tbl, "pack_sizes");
    if (const auto* trios = (*tbl)["party_trios"].as_array())
    {
        for (const auto& entry : *trios)
        {
            const auto* trio_arr = entry.as_array();
            if (trio_arr != nullptr && trio_arr->size() == 3)
            {
                std::array<std::string, 3> trio;
                for (std::size_t i = 0; i < 3; ++i)
                {
                    trio[i] = (*trio_arr)[i].value_or<std::string>("");
                }
                sweep.party_trios.push_back(std::move(trio));
            }
        }
    }
}

void LoadPresets(const toml::table& root, std::vector<PresetSpec>& out)
{
    const auto* arr = root["presets"].as_array();
    if (arr == nullptr)
    {
        return;
    }
    for (const auto& node : *arr)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        out.push_back(PresetSpec{
            .name = ReadString(*tbl, "name"),
            .curve = ReadInt(*tbl, "curve", 0),
            .world_tier = ReadInt(*tbl, "world_tier", 0),
            .director_mode = ReadInt(*tbl, "director_mode", 0),
            .player_stat_pct = ReadInt(*tbl, "player_stat_pct", 100),
            .enemy_stat_pct = ReadInt(*tbl, "enemy_stat_pct", 100),
            .party_edge_pct = ReadInt(*tbl, "party_edge_pct", 0),
            .max_level = ReadInt(*tbl, "max_level", 99),
            .boss_mode = ReadInt(*tbl, "boss_mode", 0),
            .pack_mode = ReadInt(*tbl, "pack_mode", 0),
            .exp_pct = ReadInt(*tbl, "exp_pct", 100),
            .zenny_pct = ReadInt(*tbl, "zenny_pct", 100),
            .rng_mode = ReadInt(*tbl, "rng_mode", 0),
            .battle_regen_pct = ReadInt(*tbl, "battle_regen_pct", 0),
            .field_regen_pct = ReadInt(*tbl, "field_regen_pct", 0),
            .ap_cost_pct = ReadInt(*tbl, "ap_cost_pct", 100),
            .dragon_ap_pct = ReadInt(*tbl, "dragon_ap_pct", 100),
            .master_penalty_mode = ReadInt(*tbl, "master_penalty_mode", 0),
            .spell_crit_pct = ReadInt(*tbl, "spell_crit_pct", 0),
            .uncapped_damage = ReadBool(*tbl, "uncapped_damage", false),
        });
    }
}

void LoadCharacterGrowth(const toml::table& tbl, CharacterSpec& spec)
{
    if (const auto* growth = tbl["growth"].as_array())
    {
        for (const auto& row_node : *growth)
        {
            const auto* row = row_node.as_array();
            if (row == nullptr || row->size() != 6)
            {
                continue;
            }
            std::array<int, 6> values{};
            for (std::size_t i = 0; i < 6; ++i)
            {
                values[i] = static_cast<int>((*row)[i].value_or<std::int64_t>(0));
            }
            spec.growth.push_back(values);
        }
    }
    if (const auto* tail = tbl["tail49"].as_array(); tail != nullptr && tail->size() == 6)
    {
        for (std::size_t i = 0; i < 6; ++i)
        {
            spec.tail49[i] = (*tail)[i].value_or<double>(0.0);
        }
    }
}

void LoadCharacters(const toml::table& root, std::vector<CharacterSpec>& out)
{
    const auto* arr = root["characters"].as_array();
    if (arr == nullptr)
    {
        return;
    }
    for (const auto& node : *arr)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        CharacterSpec spec;
        spec.name = ReadString(*tbl, "name");
        spec.base.hp = ReadInt(*tbl, "base_hp", 20);
        spec.base.ap = ReadInt(*tbl, "base_ap", 10);
        spec.base.pwr = ReadInt(*tbl, "base_pwr", 10);
        spec.base.def = ReadInt(*tbl, "base_def", 8);
        spec.base.agi = ReadInt(*tbl, "base_agi", 8);
        spec.base.intel = ReadInt(*tbl, "base_int", 8);
        spec.base.acc = ReadInt(*tbl, "base_acc", 90);
        spec.base.eva = ReadInt(*tbl, "base_eva", 10);
        spec.base.crit = ReadInt(*tbl, "base_crit", 6);
        LoadCharacterGrowth(*tbl, spec);
        out.push_back(std::move(spec));
    }
}

void LoadFormsAndMasters(const toml::table& root, BalanceConfig& out)
{
    if (const auto* arr = root["forms"].as_array())
    {
        for (const auto& node : *arr)
        {
            const auto* tbl = node.as_table();
            if (tbl == nullptr)
            {
                continue;
            }
            out.forms.push_back(FormSpec{
                .name = ReadString(*tbl, "name"),
                .hp_mult = ReadDouble(*tbl, "hp_mult", 1.0),
                .pwr_mult = ReadDouble(*tbl, "pwr_mult", 1.0),
                .def_mult = ReadDouble(*tbl, "def_mult", 1.0),
                .agi_mult = ReadDouble(*tbl, "agi_mult", 1.0),
                .int_mult = ReadDouble(*tbl, "int_mult", 1.0),
                .init_ap = ReadInt(*tbl, "init_ap", 0),
                .upkeep_ap = ReadInt(*tbl, "upkeep_ap", 0),
            });
        }
    }
    if (const auto* arr = root["masters"].as_array())
    {
        for (const auto& node : *arr)
        {
            const auto* tbl = node.as_table();
            if (tbl == nullptr)
            {
                continue;
            }
            out.masters.push_back(MasterSpec{
                .name = ReadString(*tbl, "name"),
                .hp_delta = ReadDouble(*tbl, "hp_delta", 0.0),
                .ap_delta = ReadDouble(*tbl, "ap_delta", 0.0),
                .pwr_delta = ReadDouble(*tbl, "pwr_delta", 0.0),
                .def_delta = ReadDouble(*tbl, "def_delta", 0.0),
                .agi_delta = ReadDouble(*tbl, "agi_delta", 0.0),
                .int_delta = ReadDouble(*tbl, "int_delta", 0.0),
            });
        }
    }
}

void LoadFormations(const toml::table& root, std::vector<FormationSpec>& out)
{
    const auto* arr = root["formations"].as_array();
    if (arr == nullptr)
    {
        return;
    }
    for (const auto& node : *arr)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        FormationSpec spec;
        spec.id = ReadInt(*tbl, "id", 0);
        spec.name = ReadString(*tbl, "name");
        if (const auto* w = (*tbl)["weights"].as_array(); w != nullptr && w->size() == 3)
        {
            for (std::size_t i = 0; i < 3; ++i)
            {
                spec.weights[i] = (*w)[i].value_or<double>(0.33);
            }
        }
        spec.pwr_mult = ReadDouble(*tbl, "pwr_mult", 1.0);
        spec.def_mult = ReadDouble(*tbl, "def_mult", 1.0);
        spec.int_mult = ReadDouble(*tbl, "int_mult", 1.0);
        spec.dmg_taken_mult = ReadDouble(*tbl, "dmg_taken_mult", 1.0);
        spec.agi_mult = ReadDouble(*tbl, "agi_mult", 1.0);
        out.push_back(std::move(spec));
    }
}

void LoadSpellsAndEnemies(const toml::table& root, BalanceConfig& out)
{
    if (const auto* arr = root["spells"].as_array())
    {
        for (const auto& node : *arr)
        {
            const auto* tbl = node.as_table();
            if (tbl == nullptr)
            {
                continue;
            }
            out.spells.push_back(SpellSpec{
                .name = ReadString(*tbl, "name"),
                .side = ReadString(*tbl, "side", "player"),
                .category = ReadString(*tbl, "category", "magic"),
                .base_value = ReadInt(*tbl, "base_value", 0),
                .ap_cost = ReadInt(*tbl, "ap_cost", 0),
                .unlock_level = ReadInt(*tbl, "unlock_level", 1),
                .element = ReadString(*tbl, "element", "None"),
                .is_aoe = ReadBool(*tbl, "is_aoe"),
                .is_dragon = ReadBool(*tbl, "is_dragon"),
                .guaranteed_crit = ReadBool(*tbl, "guaranteed_crit"),
                .elem_mod_pct = ReadInt(*tbl, "elem_mod_pct", 100),
            });
        }
    }
    if (const auto* arr = root["enemies"].as_array())
    {
        for (const auto& node : *arr)
        {
            const auto* tbl = node.as_table();
            if (tbl == nullptr)
            {
                continue;
            }
            EnemySpec spec;
            spec.name = ReadString(*tbl, "name");
            spec.tier = ReadInt(*tbl, "tier", 0);
            spec.base_level = ReadInt(*tbl, "base_level", 1);
            spec.base.hp = ReadInt(*tbl, "hp", 1);
            spec.base.ap = ReadInt(*tbl, "ap", 0);
            spec.base.pwr = ReadInt(*tbl, "pwr", 1);
            spec.base.def = ReadInt(*tbl, "def", 1);
            spec.base.agi = ReadInt(*tbl, "agi", 1);
            spec.base.intel = ReadInt(*tbl, "int", 1);
            spec.base.acc = ReadInt(*tbl, "acc", 90);
            spec.base.eva = ReadInt(*tbl, "eva", 5);
            spec.exp = ReadInt(*tbl, "exp", 0);
            spec.zenny = ReadInt(*tbl, "zenny", 0);
            spec.spell = ReadInt(*tbl, "spell", 0);
            spec.breath = ReadInt(*tbl, "breath", 0);
            spec.is_undead = ReadBool(*tbl, "is_undead");
            out.enemies.push_back(std::move(spec));
        }
    }
}

bool ValidateConfig(const BalanceConfig& cfg, std::string& error)
{
    if (cfg.characters.empty())
    {
        error = "config.toml must define at least one [[characters]] entry";
        return false;
    }
    if (cfg.forms.empty() || cfg.masters.empty() || cfg.formations.empty())
    {
        error = "config.toml must define forms, masters, and formations";
        return false;
    }
    if (cfg.enemies.empty() || cfg.spells.empty() || cfg.presets.empty())
    {
        error = "config.toml must define enemies, spells, and presets";
        return false;
    }
    if (cfg.sweep.levels.empty())
    {
        error = "config.toml [sweep].levels must not be empty";
        return false;
    }
    return true;
}

} // namespace

bool LoadBalanceConfig(const std::string& path, BalanceConfig& out, std::string& error)
{
    out = BalanceConfig{};
    toml::table root;
    try
    {
        root = toml::parse_file(path);
    }
    catch (const toml::parse_error& err)
    {
        error = "failed to parse " + path + ": " + std::string(err.description());
        return false;
    }
    if (const auto* meta = root["meta"].as_table())
    {
        out.schema_version = ReadInt(*meta, "schema_version", 1);
        out.game = ReadString(*meta, "game", "Breath of Fire III");
    }
    LoadTargets(root, out.targets);
    LoadSweep(root, out.sweep);
    LoadPresets(root, out.presets);
    LoadCharacters(root, out.characters);
    LoadFormsAndMasters(root, out);
    LoadFormations(root, out.formations);
    LoadSpellsAndEnemies(root, out);
    return ValidateConfig(out, error);
}

} // namespace balance_sim
