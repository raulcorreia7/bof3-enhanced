#include "runtime/encounter_tier_overrides.h"

#include "base/os/os.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace runtime
{
namespace
{

constexpr std::size_t kMaxEncounterIdSlots = 512U;
constexpr std::size_t kEnemyTypeSlots = 256U;
constexpr std::uint8_t kUnsetTier = 0xFFU;

struct OverrideTables
{
    std::array<std::uint8_t, kMaxEncounterIdSlots> encounter_tiers{};
    std::array<std::uint8_t, kEnemyTypeSlots> enemy_tiers{};

    constexpr OverrideTables() noexcept
    {
        encounter_tiers.fill(kUnsetTier);
        enemy_tiers.fill(kUnsetTier);
    }
};

OverrideTables s_overrides{};
std::atomic<bool> s_has_overrides{false};

#if CORE_COMPILER_GCC || CORE_COMPILER_CLANG
  #define ENCOUNTER_TIER_EXPORT CORE_EXPORT __attribute__((used))
#else
  #define ENCOUNTER_TIER_EXPORT CORE_EXPORT
#endif

} // namespace

ENCOUNTER_TIER_EXPORT void ResetEncounterTierOverrides() noexcept
{
    s_overrides.encounter_tiers.fill(kUnsetTier);
    s_overrides.enemy_tiers.fill(kUnsetTier);
    s_has_overrides.store(false, std::memory_order_release);
}

ENCOUNTER_TIER_EXPORT void SetEncounterIdTierOverride(int encounter_id,
                                                      detail::EnemyEncounterTier tier) noexcept
{
    if (encounter_id < 0 || static_cast<std::size_t>(encounter_id) >= kMaxEncounterIdSlots)
    {
        return;
    }
    s_overrides.encounter_tiers[static_cast<std::size_t>(encounter_id)] =
        static_cast<std::uint8_t>(tier);
    s_has_overrides.store(true, std::memory_order_release);
}

ENCOUNTER_TIER_EXPORT void SetEnemyTypeTierOverride(std::uint8_t enemy_type,
                                                    detail::EnemyEncounterTier tier) noexcept
{
    s_overrides.enemy_tiers[enemy_type] = static_cast<std::uint8_t>(tier);
    s_has_overrides.store(true, std::memory_order_release);
}

ENCOUNTER_TIER_EXPORT bool LookupEncounterIdTierOverride(int encounter_id,
                                                         detail::EnemyEncounterTier& out) noexcept
{
    if (!s_has_overrides.load(std::memory_order_acquire) || encounter_id < 0 ||
        static_cast<std::size_t>(encounter_id) >= kMaxEncounterIdSlots)
    {
        return false;
    }
    const std::uint8_t raw = s_overrides.encounter_tiers[static_cast<std::size_t>(encounter_id)];
    if (raw == kUnsetTier)
    {
        return false;
    }
    out = static_cast<detail::EnemyEncounterTier>(raw);
    return true;
}

ENCOUNTER_TIER_EXPORT bool LookupEnemyTypeTierOverride(std::uint8_t enemy_type,
                                                       detail::EnemyEncounterTier& out) noexcept
{
    if (!s_has_overrides.load(std::memory_order_acquire))
    {
        return false;
    }
    const std::uint8_t raw = s_overrides.enemy_tiers[enemy_type];
    if (raw == kUnsetTier)
    {
        return false;
    }
    out = static_cast<detail::EnemyEncounterTier>(raw);
    return true;
}

ENCOUNTER_TIER_EXPORT bool HasEncounterTierOverrides() noexcept
{
    return s_has_overrides.load(std::memory_order_acquire);
}

} // namespace runtime
