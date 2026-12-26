#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace runtime::data
{

// Optional runtime TOML loaders. Each reads `<data_dir>/data/data_*.toml`,
// applies valid overrides, and returns false on missing or malformed files
// while keeping compiled-in defaults active.
bool LoadEncounterTierOverrides(const std::filesystem::path& data_dir);
bool LoadMechanicCatalogOverrides(const std::filesystem::path& data_dir);
[[nodiscard]] bool ValidateScalingConfigTOML(std::string_view toml_text,
                                             std::string* error_out = nullptr);
[[nodiscard]] bool ApplyScalingConfigTOML(std::string_view toml_text);
// Layer mod `scaling_rules` on top of the cached base user `data_scaling.toml` (Layer 1).
// Passing an empty string cleanly restores Layer 1 without wiping user config.
[[nodiscard]] bool ApplyModScalingConfigTOML(std::string_view mod_toml);
bool LoadScalingConfigOverrides(const std::filesystem::path& data_dir);

} // namespace runtime::data
