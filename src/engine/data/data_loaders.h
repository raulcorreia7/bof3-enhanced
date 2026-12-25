#pragma once

#include <filesystem>

namespace runtime::data
{

// Optional runtime TOML loaders. Each reads `<data_dir>/data/data_*.toml`,
// applies valid overrides, and returns false on missing or malformed files
// while keeping compiled-in defaults active.
bool LoadEncounterTierOverrides(const std::filesystem::path& data_dir);
bool LoadMechanicCatalogOverrides(const std::filesystem::path& data_dir);

} // namespace runtime::data
