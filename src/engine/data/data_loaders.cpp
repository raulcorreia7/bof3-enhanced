#include "engine/data/data_loaders.h"

#include "base/fs/fs.h"
#if defined(ENGINE_HAS_SDL)
  #include "engine/feedback/mechanic_catalog.h"
#endif
#include "runtime/encounter_tier_overrides.h"
#include "scaling/toml_codec.h"
#include <toml++/toml.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::data
{
namespace
{

struct CachedEncounterTierRule
{
    bool is_encounter = false;
    int id = 0;
    scaling::EnemyEncounterTier tier = scaling::EnemyEncounterTier::Normal;
};

scaling::ParsedScalingBundle s_base_scaling_bundle{};
std::vector<CachedEncounterTierRule> s_base_encounter_tiers;

[[nodiscard]] std::optional<scaling::EnemyEncounterTier>
ParseEncounterTierName(std::string_view name) noexcept
{
    if (name == "normal")
    {
        return scaling::EnemyEncounterTier::Normal;
    }
    if (name == "scripted_event")
    {
        return scaling::EnemyEncounterTier::ScriptedEvent;
    }
    if (name == "mini_boss")
    {
        return scaling::EnemyEncounterTier::MiniBoss;
    }
    if (name == "major_boss")
    {
        return scaling::EnemyEncounterTier::MajorBoss;
    }
    if (name == "super_boss")
    {
        return scaling::EnemyEncounterTier::SuperBoss;
    }
    return std::nullopt;
}

void CollectEncounterEntries(const toml::array* entries, bool is_encounter,
                             std::vector<CachedEncounterTierRule>& out)
{
    if (entries == nullptr)
    {
        return;
    }
    const int max_id = is_encounter ? 511 : 255;
    for (const auto& node : *entries)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        const auto id = (*tbl)["id"].value<std::int64_t>();
        const auto tier_str = (*tbl)["tier"].value<std::string_view>();
        if (!id || !tier_str)
        {
            continue;
        }
        const auto tier = ParseEncounterTierName(*tier_str);
        if (tier && *id >= 0 && *id <= max_id)
        {
            out.push_back(
                {.is_encounter = is_encounter, .id = static_cast<int>(*id), .tier = *tier});
        }
    }
}

void ApplyCachedBaseEncounterTiers() noexcept
{
    ResetEncounterTierOverrides();
    for (const CachedEncounterTierRule& rule : s_base_encounter_tiers)
    {
        if (rule.is_encounter)
        {
            SetEncounterIdTierOverride(rule.id, rule.tier);
        }
        else
        {
            SetEnemyTypeTierOverride(static_cast<std::uint8_t>(rule.id), rule.tier);
        }
    }
}

void SyncBundleToHost(const scaling::ParsedScalingBundle& bundle, bool reset_first) noexcept
{
    SyncHostScalingConfig(bundle.config);
    if (reset_first)
    {
        ResetHostScalingOverrides();
    }
    for (const scaling::ParsedEnemyScalingRule& rule : bundle.enemy_rules)
    {
        if (rule.tier)
        {
            if (rule.enemy_type)
            {
                SetEnemyTypeTierOverride(*rule.enemy_type, *rule.tier);
            }
            if (rule.encounter_id)
            {
                SetEncounterIdTierOverride(*rule.encounter_id, *rule.tier);
            }
        }
        if (!rule.override_cfg.active)
        {
            continue;
        }
        if (rule.apply_all)
        {
            SyncHostGlobalEnemyScalingOverride(rule.override_cfg);
        }
        if (rule.enemy_type)
        {
            SyncHostEnemyTypeScalingOverride(*rule.enemy_type, rule.override_cfg);
        }
        if (rule.encounter_id)
        {
            SyncHostEncounterScalingOverride(*rule.encounter_id, rule.override_cfg);
        }
        if (rule.family)
        {
            SyncHostFamilyScalingOverride(*rule.family, rule.override_cfg);
        }
    }
}

} // namespace

bool ValidateScalingConfigTOML(std::string_view toml_text, std::string* error_out)
{
    return scaling::ValidateScalingConfigTOML(toml_text, error_out);
}

bool ApplyScalingConfigTOML(std::string_view toml_text)
{
    if (toml_text.empty())
    {
        s_base_scaling_bundle = scaling::ParsedScalingBundle{};
        ApplyCachedBaseEncounterTiers();
        ResetHostScalingConfig();
        ResetHostScalingOverrides();
        return true;
    }
    scaling::ParsedScalingBundle parsed{};
    if (!scaling::ParseScalingConfigTOML(toml_text, scaling::DefaultScalingConfig(), parsed))
    {
        return false;
    }
    s_base_scaling_bundle = std::move(parsed);
    ApplyCachedBaseEncounterTiers();
    SyncBundleToHost(s_base_scaling_bundle, true);
    return true;
}

bool ApplyModScalingConfigTOML(std::string_view mod_toml)
{
    if (mod_toml.empty())
    {
        ApplyCachedBaseEncounterTiers();
        SyncBundleToHost(s_base_scaling_bundle, true);
        return true;
    }
    scaling::ParsedScalingBundle mod_bundle{};
    if (!scaling::ParseScalingConfigTOML(mod_toml, s_base_scaling_bundle.config, mod_bundle))
    {
        return false;
    }
    ApplyCachedBaseEncounterTiers();
    SyncBundleToHost(s_base_scaling_bundle, true);
    SyncBundleToHost(mod_bundle, false);
    return true;
}

bool LoadScalingConfigOverrides(const std::filesystem::path& data_dir)
{
    const std::filesystem::path file_path = data_dir / "data" / "data_scaling.toml";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file_path, ec))
    {
        return false;
    }
    const auto bytes = core::ReadFileBytes(file_path);
    if (!bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return ApplyScalingConfigTOML(text);
}

bool LoadEncounterTierOverrides(const std::filesystem::path& data_dir)
{
    const std::filesystem::path file_path = data_dir / "data" / "data_encounter_tiers.toml";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file_path, ec))
    {
        return false;
    }
    const auto bytes = core::ReadFileBytes(file_path);
    if (!bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const toml::parse_result result = toml::parse(text, file_path.string());
    if (!result)
    {
        return false;
    }
    const toml::table& tbl = result.table();
    std::vector<CachedEncounterTierRule> rules;
    CollectEncounterEntries(tbl["encounters"].as_array(), true, rules);
    CollectEncounterEntries(tbl["enemies"].as_array(), false, rules);
    s_base_encounter_tiers = std::move(rules);
    ApplyCachedBaseEncounterTiers();
    return HasEncounterTierOverrides();
}

#if defined(ENGINE_HAS_SDL)
bool LoadMechanicCatalogOverrides(const std::filesystem::path& data_dir)
{
    return runtime::LoadMechanicCatalogOverrides(data_dir);
}
#else
bool LoadMechanicCatalogOverrides(const std::filesystem::path& /*data_dir*/)
{
    return false;
}
#endif

} // namespace runtime::data
