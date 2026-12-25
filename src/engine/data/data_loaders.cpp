#include "engine/data/data_loaders.h"

#include "base/fs/fs.h"
#if defined(ENGINE_HAS_SDL)
  #include "engine/visuals/mechanic_catalog.h"
#endif
#include "runtime/encounter_tier_overrides.h"
#include <toml++/toml.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace runtime::data
{
namespace
{

[[nodiscard]] std::optional<runtime::detail::EnemyEncounterTier>
ParseEncounterTierName(std::string_view name) noexcept
{
    if (name == "normal")
    {
        return runtime::detail::EnemyEncounterTier::Normal;
    }
    if (name == "scripted_event")
    {
        return runtime::detail::EnemyEncounterTier::ScriptedEvent;
    }
    if (name == "mini_boss")
    {
        return runtime::detail::EnemyEncounterTier::MiniBoss;
    }
    if (name == "major_boss")
    {
        return runtime::detail::EnemyEncounterTier::MajorBoss;
    }
    if (name == "super_boss")
    {
        return runtime::detail::EnemyEncounterTier::SuperBoss;
    }
    return std::nullopt;
}

void ApplyEncounterEntries(const toml::array* entries) noexcept
{
    if (entries == nullptr)
    {
        return;
    }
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
        if (tier && *id >= 0 && *id < 512)
        {
            SetEncounterIdTierOverride(static_cast<int>(*id), *tier);
        }
    }
}

void ApplyEnemyEntries(const toml::array* entries) noexcept
{
    if (entries == nullptr)
    {
        return;
    }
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
        if (tier && *id >= 0 && *id <= 255)
        {
            SetEnemyTypeTierOverride(static_cast<std::uint8_t>(*id), *tier);
        }
    }
}

} // namespace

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
    const auto parsed = toml::parse(text, file_path.string());
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    ResetEncounterTierOverrides();
    ApplyEncounterEntries(root["encounters"].as_array());
    ApplyEnemyEntries(root["enemies"].as_array());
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
