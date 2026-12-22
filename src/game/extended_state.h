#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace game
{

inline constexpr std::size_t kExtendedResistanceCount = 9U;
inline constexpr std::int16_t kUnsetResistance = -32768;
inline constexpr std::int32_t kUnsetId = -1;

struct StatScale
{
    double mult = 1.0;
    std::int64_t flat = 0;
    std::int64_t cap = 0; // 0 means unbounded (64-bit host range).
};

struct EnemyScaleSpec
{
    StatScale level{};
    StatScale hp{};
    StatScale ap{};
    StatScale power{};
    StatScale defense{};
    StatScale agility{};
    StatScale intelligence{};

    double phys_out_mult = 1.0;
    double phys_in_mult = 1.0;
    double mag_out_mult = 1.0;
    double mag_in_mult = 1.0;
    double ability_power_mult = 1.0;
    double ap_cost_mult = 1.0;

    std::array<std::int16_t, kExtendedResistanceCount> resistance_overrides{
        kUnsetResistance, kUnsetResistance, kUnsetResistance, kUnsetResistance, kUnsetResistance,
        kUnsetResistance, kUnsetResistance, kUnsetResistance, kUnsetResistance,
    };

    std::int16_t hit_rate_delta = 0;
    std::int16_t evasion_rate_delta = 0;
    std::int16_t crit_rate_delta = 0;
    std::int16_t counter_rate_delta = 0;

    std::int32_t phase_override = kUnsetId;

    double exp_mult = 1.0;
    double zenny_mult = 1.0;
    std::int64_t exp_flat = 0;
    std::int64_t zenny_flat = 0;
    std::int32_t drop_item_id = kUnsetId;
    std::int32_t drop_rate = kUnsetId;
    std::int32_t steal_item_id = kUnsetId;
    std::int32_t steal_rate = kUnsetId;
};

struct EnemyScaleEntry
{
    std::uint32_t enemy_id = 0U;
    EnemyScaleSpec spec{};
};

struct EnemySpawnRequest
{
    std::uint32_t enemy_id = 0U;
    std::int32_t slot = kUnsetId; // -1 selects the next free battle slot.
    std::int32_t x = 0;
    std::int32_t y = 0;
    bool has_scale = false;
    EnemyScaleSpec scale{};
};

struct ExtendedAttr
{
    std::string key;
    double value = 0.0;
};

struct ExtendedStats
{
    std::int64_t hp = 0;
    std::int64_t max_hp = 0;
    std::int64_t ap = 0;
    std::int64_t max_ap = 0;
    std::int64_t exp = 0;
    std::int64_t zenny = 0;
    std::int64_t level = 0;
    std::vector<ExtendedAttr> attrs;

    [[nodiscard]] double GetAttr(std::string_view key, double fallback = 0.0) const noexcept;
    void SetAttr(std::string_view key, double value);
    bool RemoveAttr(std::string_view key) noexcept;
};

struct ExtendedEntity
{
    std::string id;
    std::string kind;
    ExtendedStats stats;
    bool active = true;
};

struct ExtendedCountEntry
{
    std::uint32_t id = 0U;
    std::int64_t count = 0;
};

[[nodiscard]] std::int64_t ApplyStatScale(std::int64_t base, const StatScale& scale) noexcept;

// Host-side dynamic state sidecar persisted alongside enhanced saves.
// The retail PS1 SaveData (0x10B0 bytes) remains untouched for --vanilla and .mcr parity.
class ExtendedState
{
public:
    static constexpr std::uint32_t kFormatMagic = 0x42334558U; // "B3EX"
    static constexpr std::uint32_t kFormatVersion = 1U;

    ExtendedState() = default;
    void Clear() noexcept;
    void Reserve(std::size_t entities, std::size_t abilities = 0U, std::size_t inventory = 0U,
                 std::size_t enemy_scales = 0U, std::size_t spawns = 0U);

    // Flat sorted storage: O(log N) lookup, zero per-node heap allocations, zero string_view copy.
    [[nodiscard]] const ExtendedEntity* FindEntity(std::string_view id) const noexcept;
    [[nodiscard]] ExtendedEntity* FindEntity(std::string_view id) noexcept;
    ExtendedEntity& UpsertEntity(std::string_view id, std::string_view kind = {});
    bool RemoveEntity(std::string_view id) noexcept;

    [[nodiscard]] std::span<const ExtendedEntity> Entities() const noexcept { return m_entities; }

    void ClearEntities() noexcept { m_entities.clear(); }

    // Unbounded counts keyed by 32-bit ID (>255 / >65535 safe).
    [[nodiscard]] std::int64_t GetAbilityCount(std::uint32_t ability_id) const noexcept;
    void SetAbilityCount(std::uint32_t ability_id, std::int64_t count);
    [[nodiscard]] std::int64_t GetInventoryCount(std::uint32_t item_id) const noexcept;
    void SetInventoryCount(std::uint32_t item_id, std::int64_t count);

    [[nodiscard]] std::span<const ExtendedCountEntry> AbilityCounts() const noexcept
    {
        return m_ability_counts;
    }

    [[nodiscard]] std::span<const ExtendedCountEntry> InventoryCounts() const noexcept
    {
        return m_inventory_counts;
    }

    // Enemy scaling registry (global default + per-enemy override).
    void SetGlobalEnemyScale(const EnemyScaleSpec& spec) noexcept;
    void ClearGlobalEnemyScale() noexcept;
    void SetEnemyScale(std::uint32_t enemy_id, const EnemyScaleSpec& spec);
    bool ClearEnemyScale(std::uint32_t enemy_id) noexcept;
    void ClearAllEnemyScales() noexcept;
    [[nodiscard]] const EnemyScaleSpec* FindEnemyScale(std::uint32_t enemy_id) const noexcept;

    [[nodiscard]] const EnemyScaleSpec* GlobalEnemyScale() const noexcept
    {
        return m_has_global_enemy_scale ? &m_global_enemy_scale : nullptr;
    }

    [[nodiscard]] std::span<const EnemyScaleEntry> EnemyScales() const noexcept
    {
        return m_enemy_scales;
    }

    [[nodiscard]] std::int64_t ScaleEnemyDamage(std::uint32_t enemy_id, std::int64_t damage,
                                                bool outgoing, bool magical) const noexcept;
    [[nodiscard]] std::int64_t ScaleEnemyExp(std::uint32_t enemy_id,
                                             std::int64_t exp) const noexcept;
    [[nodiscard]] std::int64_t ScaleEnemyZenny(std::uint32_t enemy_id,
                                               std::int64_t zenny) const noexcept;
    void ApplyEnemyScaleToStats(std::uint32_t enemy_id, ExtendedStats& stats) const noexcept;

    // Pre-reserved queue for mid-fight reinforcement spawns.
    void QueueEnemySpawn(const EnemySpawnRequest& request);
    [[nodiscard]] bool PopEnemySpawn(EnemySpawnRequest& out) noexcept;

    [[nodiscard]] std::span<const EnemySpawnRequest> PendingSpawns() const noexcept
    {
        return m_pending_spawns;
    }

    void ClearPendingSpawns() noexcept { m_pending_spawns.clear(); }

    // Bounds-checked deterministic little-endian binary codec for sidecar persistence.
    void Serialize(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool Deserialize(std::span<const std::uint8_t> bytes);

private:
    std::vector<ExtendedEntity> m_entities;
    std::vector<ExtendedCountEntry> m_ability_counts;
    std::vector<ExtendedCountEntry> m_inventory_counts;
    bool m_has_global_enemy_scale = false;
    EnemyScaleSpec m_global_enemy_scale{};
    std::vector<EnemyScaleEntry> m_enemy_scales;
    std::vector<EnemySpawnRequest> m_pending_spawns;
};

[[nodiscard]] ExtendedState& ActiveExtendedState() noexcept;
void ResetExtendedState() noexcept;

} // namespace game
