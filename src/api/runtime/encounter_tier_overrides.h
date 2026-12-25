#pragma once

#include "runtime/scaling_math.h"

#include <cstdint>

namespace runtime
{

void ResetEncounterTierOverrides() noexcept;
void SetEncounterIdTierOverride(int encounter_id, detail::EnemyEncounterTier tier) noexcept;
void SetEnemyTypeTierOverride(std::uint8_t enemy_type, detail::EnemyEncounterTier tier) noexcept;
[[nodiscard]] bool LookupEncounterIdTierOverride(int encounter_id,
                                                 detail::EnemyEncounterTier& out) noexcept;
[[nodiscard]] bool LookupEnemyTypeTierOverride(std::uint8_t enemy_type,
                                               detail::EnemyEncounterTier& out) noexcept;
[[nodiscard]] bool HasEncounterTierOverrides() noexcept;

} // namespace runtime
