#include "scaling/director.h"

#include <algorithm>

namespace scaling
{
void DragonApTurnState::Reset() noexcept
{
    phase = DragonApTurnPhase::Idle;
    round = -1;
    deferred_regen = 0;
}

void DragonApTurnState::OnReverted(std::int32_t current_round) noexcept
{
    phase = DragonApTurnPhase::Reverted;
    round = current_round;
    deferred_regen = 0;
}

DragonApResolution DragonApTurnState::ResolveUpkeep(std::int32_t current_round, std::int64_t cur_ap,
                                                    std::int64_t base_upkeep,
                                                    std::int64_t ap_delta) noexcept
{
    phase = DragonApTurnPhase::Handled;
    round = current_round;
    deferred_regen = 0;
    if (ap_delta > 0)
    {
        const std::int64_t effective = base_upkeep + ap_delta;
        if (cur_ap < effective)
        {
            phase = DragonApTurnPhase::Reverted;
            return {.upkeep_cost = effective, .clear_regen_acc = true};
        }
        return {.upkeep_cost = effective, .clear_regen_acc = false};
    }
    if (ap_delta < 0)
    {
        if (cur_ap < base_upkeep)
        {
            phase = DragonApTurnPhase::Reverted;
            return {.upkeep_cost = base_upkeep, .clear_regen_acc = true};
        }
        const std::int64_t net = base_upkeep + ap_delta;
        if (net > 0)
        {
            return {.upkeep_cost = net, .clear_regen_acc = false};
        }
        deferred_regen = net;
        return {.upkeep_cost = 0, .clear_regen_acc = false};
    }
    return {.upkeep_cost = base_upkeep, .clear_regen_acc = false};
}

DragonApRegenConsumeResult DragonApTurnState::ConsumeRegenHook(std::int32_t current_round,
                                                               bool mid_revert,
                                                               std::int64_t base_value) noexcept
{
    if (mid_revert || (phase == DragonApTurnPhase::Reverted && round == current_round))
    {
        return {.handled = true, .clear_regen_acc = true, .value = base_value};
    }
    if (phase == DragonApTurnPhase::Handled && round == current_round)
    {
        const std::int64_t deferred = deferred_regen;
        deferred_regen = 0;
        return {.handled = true, .clear_regen_acc = false, .value = base_value + deferred};
    }
    return {.handled = false, .clear_regen_acc = false, .value = base_value};
}

int EvalDirectorMomentumBonusPct(int stomp_streak) noexcept
{
    constexpr int kMomentumPctPerStomp = 8;
    constexpr int kMomentumMaxPct = 24;
    if (stomp_streak <= 0)
    {
        return 0;
    }
    return std::min(stomp_streak * kMomentumPctPerStomp, kMomentumMaxPct);
}

void ResetDirectorDisabled(DragonTrialDirectorState& state) noexcept
{
    state.active_tier = std::clamp(state.baseline_tier, kWorldTierMin, kWorldTierMax);
    state.phase = DirectorPhase::Disabled;
    state.stomp_streak = 0;
    state.struggle_streak = 0;
    state.cooldown_battles = 0;
    state.tension = 0;
}

void EnterDirectorShift(DragonTrialDirectorState& state, int mode, int delta,
                        DirectorPhase shift_phase, const ScalingConfig* config) noexcept
{
    const ScalingConfig& cfg = config != nullptr ? *config : ActiveScalingConfig();
    const int drift = cfg.Director(mode).max_drift;
    const int max_tier_cap = std::clamp(cfg.dragon_tier.max_tier, 1, kWorldTierMax);
    const int min_tier =
        drift > 0 ? std::max(kWorldTierMin, state.baseline_tier - drift) : kWorldTierMin;
    const int max_tier =
        drift > 0 ? std::min(max_tier_cap, state.baseline_tier + drift) : max_tier_cap;
    state.active_tier = std::clamp(state.active_tier + delta, min_tier, max_tier);
    state.phase = shift_phase;
    state.stomp_streak = 0;
    state.struggle_streak = 0;
    state.tension = 0;
    state.cooldown_battles = kDirectorCooldownBattles;
}

void EnterDirectorShift(DragonTrialDirectorState& state, int delta,
                        DirectorPhase shift_phase) noexcept
{
    EnterDirectorShift(state, kDirectorOff, delta, shift_phase, nullptr);
}

bool IsCleanStompSample(const DirectorBattleSample& sample) noexcept
{
    return sample.turns <= kDirectorStompTurnsMax &&
           sample.avg_party_hp_pct >= kDirectorStompHpMinPct && sample.ko_count == 0 &&
           !sample.party_wiped;
}

bool IsGruelingWinSample(const DirectorBattleSample& sample) noexcept
{
    constexpr int kDirectorBossGruelingTurnsMin = 16;
    const int turns_limit =
        sample.is_boss ? kDirectorBossGruelingTurnsMin : kDirectorGruelingTurnsMin;
    return sample.ko_count >= kDirectorGruelingKoMin ||
           sample.avg_party_hp_pct < kDirectorGruelingHpMaxPct || sample.turns >= turns_limit;
}

int EvalDirectorBattleDelta(const DirectorBattleSample& sample) noexcept
{
    constexpr int kStrongStompDelta = 30;
    constexpr int kCleanWinDelta = 20;
    constexpr int kGruelingDelta = -30;
    constexpr int kStrainDelta = -15;
    constexpr int kCleanWinTurnsMax = 5;
    constexpr int kCleanWinHpMinPct = 80;
    constexpr int kStrainHpMaxPct = 45;
    if (IsCleanStompSample(sample))
    {
        return kStrongStompDelta;
    }
    if (sample.turns <= kCleanWinTurnsMax && sample.avg_party_hp_pct >= kCleanWinHpMinPct &&
        sample.ko_count == 0 && !sample.party_wiped)
    {
        return kCleanWinDelta;
    }
    if (IsGruelingWinSample(sample))
    {
        return kGruelingDelta;
    }
    if (sample.ko_count == 1 || sample.avg_party_hp_pct < kStrainHpMaxPct)
    {
        return kStrainDelta;
    }
    return 0;
}

void ApplyDirectorBattleOutcome(DragonTrialDirectorState& state, int mode,
                                const DirectorBattleSample& sample,
                                const ScalingConfig* config) noexcept
{
    constexpr int kDirectorReliefThreshold = -60;
    if (sample.party_wiped || sample.escaped_struggle)
    {
        EnterDirectorShift(state, mode, -1, DirectorPhase::Relief, config);
        return;
    }
    const int delta = EvalDirectorBattleDelta(sample);
    if (delta > 0)
    {
        state.struggle_streak = 0;
        if (IsCleanStompSample(sample))
        {
            ++state.stomp_streak;
        }
        state.tension = std::max(0, state.tension) + delta;
        const DirectorModeTuning& tuning =
            (config != nullptr ? *config : ActiveScalingConfig()).Director(mode);
        if (state.tension >= tuning.escalate_tension ||
            state.stomp_streak >= tuning.stomp_threshold)
        {
            EnterDirectorShift(state, mode, 1, DirectorPhase::Escalating, config);
            return;
        }
        state.phase = DirectorPhase::Steady;
        return;
    }
    if (delta < 0)
    {
        state.stomp_streak = 0;
        if (IsGruelingWinSample(sample))
        {
            ++state.struggle_streak;
        }
        state.tension = std::min(0, state.tension) + delta;
        if (state.tension <= kDirectorReliefThreshold ||
            state.struggle_streak >= kDirectorGruelingStreakThreshold)
        {
            EnterDirectorShift(state, mode, -1, DirectorPhase::Relief, config);
            return;
        }
        state.phase = DirectorPhase::Steady;
        return;
    }
    state.stomp_streak = 0;
    state.struggle_streak = 0;
    state.tension /= 2;
    state.phase = DirectorPhase::Steady;
}

void StepDragonTrialDirector(DragonTrialDirectorState& state, int mode,
                             const DirectorBattleSample& sample,
                             const ScalingConfig* config) noexcept
{
    if (mode <= kDirectorOff || mode > kMaxDirectorMode)
    {
        ResetDirectorDisabled(state);
        return;
    }
    if (sample.is_scripted)
    {
        return;
    }
    if (state.phase == DirectorPhase::Disabled)
    {
        state.active_tier = std::clamp(state.baseline_tier, kWorldTierMin, kWorldTierMax);
        state.phase = DirectorPhase::Calibrating;
    }
    if (state.cooldown_battles > 0)
    {
        --state.cooldown_battles;
        state.phase =
            (state.cooldown_battles == 0) ? DirectorPhase::Steady : DirectorPhase::Cooldown;
        return;
    }
    ApplyDirectorBattleOutcome(state, mode, sample, config);
}

} // namespace scaling
