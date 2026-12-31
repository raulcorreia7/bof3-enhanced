#pragma once

#include "compat/psx/gpu/aura_abi.h"
#include "compat/psx/gpu/scene.h"

#include <cstddef>
#include <cstdint>

namespace bof3
{

enum class AuraArchetype : std::uint32_t
{
    kGenericEnemy = 0U,
    kRyuYoung,
    kRyuAdult,
    kRei,
    kWeretiger,
    kNinaYoung,
    kNinaAdult,
    kMomo,
    kGarr,
    kPeco,
    kTeepo,
    kDragonWhelp,
    kDragonStandard,
    kDragonWarrior,
    kDragonKaiser,
    kDragonBehemoth,
    kDragonPygmy,
    kDragonTiamat,
    kDragonMyrmidon,
    kBossMyria,
    kBossGazer,
    kBossAngler,
    kBossNue,
    kBossElder,
    kBossGaist,
    kBossZombieDragon,
    kCount,
};

enum class AuraStatusState : std::uint32_t
{
    kNone = 0U,
    kParalysis,
    kBlind,
    kSilence,
    kConfusion,
    kSleep,
    kPoison,
    kPetrified,
    kEgg,
    kBarrier,
    kShield,
    kFocus,
    kExamine,
    kLearn,
    kOffenseUp,
    kDefenseUp,
    kSpeedUp,
    kMindUp,
    kStatDown,
    kHolyVuln,
    kFireVuln,
    kRegen,
    kCurse,
    kDragonForm,
    kWeretigerForm,
    kCount,
};

enum class AuraActionType : std::uint32_t
{
    kIdle = 0U,
    kAnticipation,
    kChannel,
    kRelease,
    kAttack,
    kGuard,
    kHitReaction,
    kSettle,
    kCount,
};

// Pure deterministic builder for unit tests and live battle submission.
[[nodiscard]] bool BuildTailoredAuraSample(const BattleCombatantVisual& combatant,
                                           AuraArchetype archetype, AuraStatusState state,
                                           AuraActionType action, std::uint32_t anim_phase,
                                           float anim_progress, float time_sec,
                                           std::uint32_t scene_generation,
                                           std::uint32_t action_serial, EngineAuraSample& out,
                                           float facing = 1.0F) noexcept;

[[nodiscard]] AuraArchetype ResolveAuraArchetype(const BattleCombatantVisual& c) noexcept;
[[nodiscard]] AuraStatusState ResolveAuraStatus(const BattleCombatantVisual& c) noexcept;

// Resolves all active combatants from the live FieldEnvironment and submits via
// HookSystem::AuraHost.
void SubmitTailoredBattleAuras(FieldEnvironment& env) noexcept;
void ResetTailoredAuraTracker() noexcept;

} // namespace bof3
