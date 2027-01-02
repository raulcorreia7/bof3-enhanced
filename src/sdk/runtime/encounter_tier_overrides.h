#pragma once

#include "engine/scaling/config.h"

#include <cstdint>

namespace runtime
{

void ResetEncounterTierOverrides() noexcept;
void SetEncounterIdTierOverride(int encounter_id, scaling::EnemyEncounterTier tier) noexcept;
void SetEnemyTypeTierOverride(std::uint8_t enemy_type, scaling::EnemyEncounterTier tier) noexcept;
[[nodiscard]] bool LookupEncounterIdTierOverride(int encounter_id,
                                                 scaling::EnemyEncounterTier& out) noexcept;
[[nodiscard]] bool LookupEnemyTypeTierOverride(std::uint8_t enemy_type,
                                               scaling::EnemyEncounterTier& out) noexcept;
[[nodiscard]] bool HasEncounterTierOverrides() noexcept;

[[nodiscard]] const scaling::ScalingConfig& HostScalingConfig() noexcept;
void SyncHostScalingConfig(const scaling::ScalingConfig& config) noexcept;
void ResetHostScalingConfig() noexcept;
void SyncHostGlobalEnemyScalingOverride(const scaling::EnemyScalingOverride& override_cfg) noexcept;
void SyncHostEnemyTypeScalingOverride(std::uint8_t enemy_type,
                                      const scaling::EnemyScalingOverride& override_cfg) noexcept;
void SyncHostEncounterScalingOverride(int encounter_id,
                                      const scaling::EnemyScalingOverride& override_cfg) noexcept;
void SyncHostFamilyScalingOverride(scaling::EnemyFamily family,
                                   const scaling::EnemyScalingOverride& override_cfg) noexcept;
void ResetHostScalingOverrides() noexcept;
[[nodiscard]] scaling::EnemyScalingOverride
ResolveHostEnemyScalingOverride(int enemy_type, int encounter_id,
                                scaling::EnemyFamily family) noexcept;

} // namespace runtime
