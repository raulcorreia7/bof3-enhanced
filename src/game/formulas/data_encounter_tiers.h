#pragma once

#include "game/enemy.h"

#include "battle/records.h"
#include "runtime/encounter_tier_overrides.h"
#include "runtime/scaling_math.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace bof3
{
[[nodiscard]] constexpr std::uint8_t EnemyTypeByte(EnemyId id) noexcept
{
    return static_cast<std::uint8_t>(static_cast<unsigned>(id) & 0xFFU);
}

struct EncounterTierEntry
{
    BattleEncounterId encounter;
    runtime::detail::EnemyEncounterTier tier;
};

inline constexpr std::array<EncounterTierEntry, 52> kEncounterTierEntries = {{
    {BATTLE_ENC_GARY_MOGU, runtime::detail::EnemyEncounterTier::ScriptedEvent},
    {BATTLE_ENC_NUE_MOUNT_GLAUS, runtime::detail::EnemyEncounterTier::ScriptedEvent},
    {BATTLE_ENC_NUE_CAVE, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_MINER_ENGINEER, runtime::detail::EnemyEncounterTier::Normal},
    {BATTLE_ENC_ENGINEER_FOREMAN, runtime::detail::EnemyEncounterTier::Normal},
    {BATTLE_ENC_MINER_FOREMAN, runtime::detail::EnemyEncounterTier::Normal},
    {BATTLE_ENC_WORKER_OPERATOR, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_TORAST, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_KASSEN, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_GALTEL, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_DOKSEN, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_AMALGAM, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_BALIO_SUNDER_CAPTURE, runtime::detail::EnemyEncounterTier::ScriptedEvent},
    {BATTLE_ENC_ROCKY, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_POOCH, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_BALIO_SUNDER_RESCUE, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_MUTANT, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_CONTEST_CLAW, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_CONTEST_CAWER, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_CONTEST_PATRIO, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_CONTEST_EMITAI, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_CONTEST_GARR, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_BULLY, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_STALLION, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_BEYD_TRAINING_1, runtime::detail::EnemyEncounterTier::ScriptedEvent},
    {BATTLE_ENC_BEYD_TRAINING_2, runtime::detail::EnemyEncounterTier::ScriptedEvent},
    {BATTLE_ENC_BEYD_ZIG_DUEL, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_GAZER, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_DOLPHIN, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_GISSHAN, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_GARR_ANGEL_TOWER, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_DRAGON_ZOMBIE, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_WERETIGER, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_MIKBA, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_GAIST, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_ANGLER, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_ELDER, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_AMMONITE, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_SAMPLE_1, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_2, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_3, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_4, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_5, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_6, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_7, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_8, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_9, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SAMPLE_10, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_MANMO, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_CHIMERA, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_ARWAN, runtime::detail::EnemyEncounterTier::MajorBoss},
    {BATTLE_ENC_DRAGON_LORD, runtime::detail::EnemyEncounterTier::SuperBoss},
}};

inline constexpr std::array<EncounterTierEntry, 3> kLateEncounterTierEntries = {{
    {BATTLE_ENC_HUGE_SLUG, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_SHROOM, runtime::detail::EnemyEncounterTier::MiniBoss},
    {BATTLE_ENC_MYRIA, runtime::detail::EnemyEncounterTier::SuperBoss},
}};

[[nodiscard]] consteval auto BuildEncounterTierTable() noexcept
{
    std::array<runtime::detail::EnemyEncounterTier, BATTLE_ENC_COUNT> table{};
    table.fill(runtime::detail::EnemyEncounterTier::Normal);
    for (const auto& entry : kEncounterTierEntries)
    {
        table[static_cast<std::size_t>(entry.encounter)] = entry.tier;
    }
    for (const auto& entry : kLateEncounterTierEntries)
    {
        table[static_cast<std::size_t>(entry.encounter)] = entry.tier;
    }
    return table;
}

inline constexpr auto kEncounterTierTable = BuildEncounterTierTable();

inline constexpr std::array<EnemyId, 8> kScriptedEnemyIds = {
    ENEMY_ID_NUE_MOUNT_GLAUS, ENEMY_ID_GARY,    ENEMY_ID_MOGU, ENEMY_ID_NINA,
    ENEMY_ID_DODAI_1,         ENEMY_ID_DODAI_2, ENEMY_ID_BEYD, ENEMY_ID_BEYD_ALT,
};
inline constexpr std::array<EnemyId, 6> kSuperBossEnemyIds = {
    ENEMY_ID_GOO_KING, ENEMY_ID_ARCH_MAGE, ENEMY_ID_D_LORD,
    ENEMY_ID_DRAK,     ENEMY_ID_BERSERKER, ENEMY_ID_MYRIA,
};
inline constexpr std::array<EnemyId, 24> kMajorBossEnemyIds = {
    ENEMY_ID_NUE_CAVE,     ENEMY_ID_AMALGAM,   ENEMY_ID_BALIO,   ENEMY_ID_SUNDER,
    ENEMY_ID_MUTANT,       ENEMY_ID_STALLION,  ENEMY_ID_EMITAI,  ENEMY_ID_GARR_CONTEST,
    ENEMY_ID_GAZER,        ENEMY_ID_DOLPHIN,   ENEMY_ID_GISSHAN, ENEMY_ID_GARR_ANGEL_TOWER,
    ENEMY_ID_D_ZOMBIE,     ENEMY_ID_WERETIGER, ENEMY_ID_MIKBA,   ENEMY_ID_ZOMBIE_DRAGON,
    ENEMY_ID_GAIST,        ENEMY_ID_ANGLER,    ENEMY_ID_ELDER,   ENEMY_ID_AMMONITE,
    ENEMY_ID_AMMONITE_ALT, ENEMY_ID_MANMO,     ENEMY_ID_CHIMERA, ENEMY_ID_ARWAN,
};
inline constexpr std::array<EnemyId, 34> kMiniBossEnemyIds = {
    ENEMY_ID_OPERATOR,  ENEMY_ID_TORAST,    ENEMY_ID_KASSEN,      ENEMY_ID_GALTEL,
    ENEMY_ID_DOKSEN,    ENEMY_ID_GOO_TITAN, ENEMY_ID_BOSS_GOBLIN, ENEMY_ID_ROCKY,
    ENEMY_ID_POOCH,     ENEMY_ID_CLAW,      ENEMY_ID_CAWER,       ENEMY_ID_PATRIO,
    ENEMY_ID_GOLEM,     ENEMY_ID_GOLEM_ALT, ENEMY_ID_BULLY_1,     ENEMY_ID_BULLY_2,
    ENEMY_ID_BULLY_3,   ENEMY_ID_ZIG,       ENEMY_ID_SCYLLA,      ENEMY_ID_CHARYBDIS,
    ENEMY_ID_CEREBUS,   ENEMY_ID_ADEPT,     ENEMY_ID_REAPER,      ENEMY_ID_REVENANT,
    ENEMY_ID_BOLT_LORD, ENEMY_ID_KING_TOAD, ENEMY_ID_RED_DRAKE,   ENEMY_ID_ICE_DRAKE,
    ENEMY_ID_GIANT_ORC, ENEMY_ID_PLANT_42,  ENEMY_ID_GOLD_EGG,    ENEMY_ID_TANK_BOT,
    ENEMY_ID_HUGE_SLUG, ENEMY_ID_SHROOM,
};

template <std::size_t N>
[[nodiscard]] constexpr bool ContainsEnemyId(const std::array<EnemyId, N>& table,
                                             std::uint8_t enemy_type) noexcept
{
    return std::ranges::any_of(table, [enemy_type](EnemyId id)
                               { return EnemyTypeByte(id) == enemy_type; });
}

[[nodiscard]] constexpr runtime::detail::EnemyEncounterTier
ResolveEnemyEncounterTier(int encounter_id) noexcept
{
    if !consteval
    {
        runtime::detail::EnemyEncounterTier overridden{};
        if (runtime::LookupEncounterIdTierOverride(encounter_id, overridden))
        {
            return overridden;
        }
    }
    if (encounter_id <= BATTLE_ENC_RANDOM)
    {
        return runtime::detail::EnemyEncounterTier::Normal;
    }
    const auto idx = static_cast<std::size_t>(encounter_id);
    if (idx < kEncounterTierTable.size())
    {
        return kEncounterTierTable[idx];
    }
    return runtime::detail::EnemyEncounterTier::MajorBoss;
}

[[nodiscard]] constexpr runtime::detail::EnemyEncounterTier
ClassifyEnemyTypeOverride(std::uint8_t enemy_type, bool& matched) noexcept
{
    if !consteval
    {
        runtime::detail::EnemyEncounterTier overridden{};
        if (runtime::LookupEnemyTypeTierOverride(enemy_type, overridden))
        {
            matched = true;
            return overridden;
        }
    }
    matched = true;
    if (ContainsEnemyId(kScriptedEnemyIds, enemy_type))
    {
        return runtime::detail::EnemyEncounterTier::ScriptedEvent;
    }
    if (ContainsEnemyId(kSuperBossEnemyIds, enemy_type))
    {
        return runtime::detail::EnemyEncounterTier::SuperBoss;
    }
    if (ContainsEnemyId(kMajorBossEnemyIds, enemy_type))
    {
        return runtime::detail::EnemyEncounterTier::MajorBoss;
    }
    if (enemy_type == EnemyTypeByte(ENEMY_ID_MAGE_GOO))
    {
        return runtime::detail::EnemyEncounterTier::Normal;
    }
    if (ContainsEnemyId(kMiniBossEnemyIds, enemy_type) ||
        (enemy_type >= EnemyTypeByte(ENEMY_ID_SAMPLE_1) &&
         enemy_type <= EnemyTypeByte(ENEMY_ID_SAMPLE_12)))
    {
        return runtime::detail::EnemyEncounterTier::MiniBoss;
    }
    matched = false;
    return runtime::detail::EnemyEncounterTier::Normal;
}

[[nodiscard]] constexpr runtime::detail::EnemyEncounterTier
ClassifyEnemyEncounterTier(int encounter_id, std::uint8_t enemy_type, bool has_boss_hook) noexcept
{
    // Explicit ScriptedEvent encounters take precedence over enemy_type overrides.
    if (encounter_id != BATTLE_ENC_RANDOM && ResolveEnemyEncounterTier(encounter_id) ==
                                                 runtime::detail::EnemyEncounterTier::ScriptedEvent)
    {
        return runtime::detail::EnemyEncounterTier::ScriptedEvent;
    }
    bool type_matched = false;
    const runtime::detail::EnemyEncounterTier type_tier =
        ClassifyEnemyTypeOverride(enemy_type, type_matched);
    if (type_matched && type_tier != runtime::detail::EnemyEncounterTier::Normal)
    {
        return type_tier;
    }
    if (encounter_id != BATTLE_ENC_RANDOM)
    {
        return ResolveEnemyEncounterTier(encounter_id);
    }
    if (type_matched)
    {
        return type_tier;
    }
    return has_boss_hook ? runtime::detail::EnemyEncounterTier::MajorBoss
                         : runtime::detail::EnemyEncounterTier::Normal;
}
} // namespace bof3
