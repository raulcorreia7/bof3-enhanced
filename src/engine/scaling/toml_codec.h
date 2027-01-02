#pragma once

#include "engine/scaling/config.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scaling
{
struct ParsedEnemyScalingRule
{
    bool apply_all = false;
    std::optional<std::uint8_t> enemy_type;
    std::optional<int> encounter_id;
    std::optional<EnemyFamily> family;
    std::optional<EnemyEncounterTier> tier;
    EnemyScalingOverride override_cfg{};
};

struct ParsedScalingBundle
{
    ScalingConfig config = DefaultScalingConfig();
    std::vector<ParsedEnemyScalingRule> enemy_rules;
};

// Parse TOML overrides on top of `base_config` into `out_bundle`.
// Rejects unknown sections, unknown/misspelled keys, wrong types, NaN/Inf, and out-of-range values
// with a clear diagnostic in `error_out` (if non-null).
[[nodiscard]] bool ParseScalingConfigTOML(std::string_view toml_text,
                                          const ScalingConfig& base_config,
                                          ParsedScalingBundle& out_bundle,
                                          std::string* error_out = nullptr);

[[nodiscard]] bool ValidateScalingConfigTOML(std::string_view toml_text,
                                             std::string* error_out = nullptr);

// Apply parsed config + enemy overrides to the active in-process scaling store.
// When `reset_enemy_overrides` is true, clears prior enemy overrides before applying.
void ApplyParsedScalingBundle(const ParsedScalingBundle& bundle,
                              bool reset_enemy_overrides = true) noexcept;

// Serialize a complete ScalingConfig to canonical TOML using the exact same metadata tables.
[[nodiscard]] std::string SerializeScalingConfigTOML(const ScalingConfig& config);

} // namespace scaling
