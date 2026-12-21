#include "api/runtime/feedback.h"
#include "engine/feedback/feedback.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <utility>
#include <vector>

namespace
{

struct MotorCall
{
    std::uint16_t low = 0U;
    std::uint16_t high = 0U;
    std::uint32_t ms = 0U;
};

struct TriggerCall
{
    std::uint16_t left = 0U;
    std::uint16_t right = 0U;
    std::uint32_t ms = 0U;
};

class SpyFeedbackSink final : public engine::IFeedbackSink
{
public:
    bool SetMotors(std::uint16_t low, std::uint16_t high, std::uint32_t ms) noexcept override
    {
        motors.push_back(MotorCall{low, high, ms});
        return true;
    }

    bool SetTriggers(std::uint16_t left, std::uint16_t right, std::uint32_t ms) noexcept override
    {
        triggers.push_back(TriggerCall{left, right, ms});
        return true;
    }

    void SetShake(float dx_norm, float dy_norm) noexcept override
    {
        shakes.emplace_back(dx_norm, dy_norm);
        last_shake = {dx_norm, dy_norm};
    }

    void StopAll() noexcept override
    {
        ++stops;
        last_shake = {0.0F, 0.0F};
    }

    void Clear()
    {
        motors.clear();
        triggers.clear();
        shakes.clear();
        stops = 0;
        last_shake = {0.0F, 0.0F};
    }

    std::vector<MotorCall> motors;
    std::vector<TriggerCall> triggers;
    std::vector<std::pair<float, float>> shakes;
    std::pair<float, float> last_shake{0.0F, 0.0F};
    int stops = 0;
};

machine::FeedbackEvent MakeEvent(machine::FeedbackCueId cue, float intensity = 1.0F)
{
    return machine::FeedbackEvent{
        .cue = cue,
        .category = engine::GetFeedbackPattern(cue).category,
        .reserved = 0U,
        .intensity = intensity,
    };
}

} // namespace

TEST_CASE("feedback priority and preemption")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiCursorMove), 100U));
    CHECK(mixer.ActivePriority() == 1U);
    CHECK(sink.motors.size() == 1U);

    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Crit), 105U));
    CHECK(mixer.ActivePriority() == 7U);
    CHECK(sink.motors.size() == 2U);

    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiCursorMove), 160U));
    CHECK(mixer.ActivePriority() == 7U);
    CHECK(sink.motors.size() >= 2U);

    mixer.Step(105U + 160U);
    CHECK(!mixer.IsActive());
    CHECK(sink.stops == 1);
}

TEST_CASE("feedback cooldown and rate limiting")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    int accepted = 0;
    for (std::uint64_t t = 0U; t <= 20U; t += 2U)
    {
        if (mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiCursorMove), t))
        {
            ++accepted;
        }
        mixer.Step(t);
    }
    CHECK(accepted == 1);
    CHECK(sink.motors.size() == 1U);

    mixer.Step(25U);
    CHECK(!mixer.IsActive());
    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiCursorMove), 30U));
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiCursorMove), 50U));
    CHECK(sink.motors.size() == 2U);
}

TEST_CASE("feedback multi-step envelopes and shake decay")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 100, .screen_shake = 100});

    // DragonShift: 70ms attack -> 140ms sustain -> 70ms release -> stop at 280ms.
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::DragonShift), 1000U));
    CHECK(sink.motors.size() == 1U);
    CHECK(sink.motors[0].ms == 70U);
    CHECK((sink.last_shake.first != 0.0F || sink.last_shake.second != 0.0F));

    mixer.Step(1069U);
    CHECK(sink.motors.size() == 1U);
    mixer.Step(1070U);
    CHECK(sink.motors.size() == 2U);
    CHECK(sink.motors[1].ms == 140U);
    mixer.Step(1210U);
    CHECK(sink.motors.size() == 3U);
    CHECK(sink.motors[2].ms == 70U);
    mixer.Step(1280U);
    CHECK(!mixer.IsActive());
    CHECK(sink.last_shake.first == 0.0F);
    CHECK(sink.last_shake.second == 0.0F);
    CHECK(sink.stops == 1);

    // UiError: 40ms -> 30ms silent -> 50ms -> stop at 120ms.
    sink.Clear();
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiError), 2000U));
    CHECK(sink.motors.size() == 1U);
    mixer.Step(2040U);
    CHECK(sink.motors.size() == 2U);
    CHECK(sink.motors[1].low == 0U);
    CHECK(sink.motors[1].high == 0U);
    CHECK(sink.last_shake.first == 0.0F);
    CHECK(sink.last_shake.second == 0.0F);
    mixer.Step(2070U);
    CHECK(sink.motors.size() == 3U);
    CHECK(sink.motors[2].ms == 50U);
    mixer.Step(2120U);
    CHECK(!mixer.IsActive());
    CHECK(sink.stops == 1);
}

TEST_CASE("feedback category gating and scaling")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);

    mixer.Configure(engine::FeedbackSettings{
        .master_strength = 50,
        .screen_shake = 0,
        .combat = true,
        .field = true,
        .menu_ui = false,
    });
    CHECK((mixer.ActiveCategoryMask() & machine::kFeedbackMaskMenuUI) == 0U);
    CHECK((mixer.ActiveCategoryMask() & machine::kFeedbackMaskMod) != 0U);
    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiConfirm), 0U));
    CHECK(sink.motors.empty());

    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Crit), 100U));
    CHECK(sink.motors.size() == 1U);
    // Crit first-step low=0.85 scaled by 0.50 -> ~27852.
    CHECK(sink.motors[0].low == static_cast<std::uint16_t>(std::lround(0.85F * 0.50F * 65535.0F)));
    CHECK(sink.last_shake.first == 0.0F);
    CHECK(sink.last_shake.second == 0.0F);

    sink.Clear();
    mixer.Configure(engine::FeedbackSettings{
        .master_strength = 0,
        .screen_shake = 100,
        .combat = true,
        .field = true,
        .menu_ui = true,
    });
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Crit), 500U));
    CHECK(sink.motors.size() == 1U);
    CHECK(sink.motors[0].low == 0U);
    CHECK(sink.motors[0].high == 0U);
    CHECK((sink.last_shake.first != 0.0F || sink.last_shake.second != 0.0F));
    mixer.Step(660U);
    CHECK(sink.last_shake.first == 0.0F);
    CHECK(sink.last_shake.second == 0.0F);
}

TEST_CASE("feedback preview respects zero strength")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);

    mixer.Configure(engine::FeedbackSettings{.master_strength = 0, .screen_shake = 0});
    CHECK(mixer.ActiveCategoryMask() == 0U);
    CHECK(!mixer.Preview(0U));
    CHECK(sink.motors.empty());

    sink.Clear();
    mixer.Configure(engine::FeedbackSettings{.master_strength = 60, .screen_shake = 0});
    CHECK(mixer.Preview(100U));
    CHECK(sink.motors.size() == 1U);
    CHECK(sink.motors[0].low == 0U);
    CHECK(sink.motors[0].high == static_cast<std::uint16_t>(std::lround(0.45F * 0.60F * 65535.0F)));
    mixer.Step(100U + 70U);
    CHECK(sink.motors.size() == 2U);
    CHECK(sink.motors[1].low == 0U);
    CHECK(sink.motors[1].high == 0U);
    mixer.Step(100U + 70U + 55U);
    CHECK(sink.motors.size() == 3U);
    CHECK(sink.motors[2].high == 0U);
    CHECK(sink.motors[2].low == static_cast<std::uint16_t>(std::lround(0.55F * 0.60F * 65535.0F)));
    mixer.Step(100U + 70U + 55U + 90U);
    CHECK(sink.motors.size() == 4U);
    CHECK(sink.motors[3].low == 0U);
    CHECK(sink.motors[3].high == 0U);
    mixer.Step(100U + 70U + 55U + 90U + 55U);
    CHECK(sink.motors.size() == 5U);
    CHECK(sink.motors[4].low == static_cast<std::uint16_t>(std::lround(0.80F * 0.60F * 65535.0F)));
    mixer.Step(100U + 70U + 55U + 90U + 55U + 140U);
    CHECK(!mixer.IsActive());
    CHECK(sink.stops == 1);
}

TEST_CASE("feedback expanded cue patterns are valid")
{
    const auto revive = engine::GetFeedbackPattern(machine::FeedbackCueId::Revive);
    CHECK(revive.category == machine::FeedbackCategory::Combat);
    CHECK(revive.priority == 6U);
    CHECK(revive.cooldown_ms == 200U);
    CHECK(revive.steps.size() == 3U);

    const auto slack = engine::GetFeedbackPattern(machine::FeedbackCueId::FishingTensionSlack);
    CHECK(slack.category == machine::FeedbackCategory::Minigame);
    CHECK(slack.priority == 3U);
    CHECK(slack.cooldown_ms == 200U);
    CHECK(slack.steps.size() == 1U);

    const auto master_quit = engine::GetFeedbackPattern(machine::FeedbackCueId::UiMasterQuit);
    CHECK(master_quit.category == machine::FeedbackCategory::MenuUI);
    CHECK(master_quit.priority == 3U);
    CHECK(master_quit.cooldown_ms == 150U);
    CHECK(master_quit.steps.size() == 2U);

    const auto sort = engine::GetFeedbackPattern(machine::FeedbackCueId::UiSort);
    CHECK(sort.category == machine::FeedbackCategory::MenuUI);
    CHECK(sort.priority == 2U);
    CHECK(sort.cooldown_ms == 80U);
    CHECK(sort.steps.size() == 1U);
}

TEST_CASE("feedback same-priority combat hit preemption")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    // OutgoingHit: pri 4, cooldown 45ms, duration 60ms.
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::OutgoingHit), 100U));
    CHECK(sink.motors.size() == 1U);

    // Before cooldown (30ms < 45ms), both same-cue and peer same-priority hit are blocked.
    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::OutgoingHit), 130U));
    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::LightHit), 130U));
    CHECK(sink.motors.size() == 1U);

    // At 45ms (cooldown elapsed, envelope still active < 65ms), same-priority combat hits preempt.
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::OutgoingHit), 145U));
    CHECK(sink.motors.size() == 2U);
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::LightHit), 190U));
    CHECK(sink.motors.size() == 3U);

    // Non-combat-hit same-priority cues still do not preempt active envelopes.
    mixer.Step(300U);
    CHECK(!mixer.IsActive());
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiSave), 500U));
    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiMasterQuit), 650U));
}

TEST_CASE("feedback heartbeat anti-fatigue cooldown")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    CHECK(engine::GetFeedbackPattern(machine::FeedbackCueId::Heartbeat).cooldown_ms == 1800U);
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Heartbeat), 1000U));
    CHECK(sink.motors.size() == 1U);

    mixer.Step(1300U);
    CHECK(!mixer.IsActive());
    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::Heartbeat), 2799U));
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Heartbeat), 2800U));
    CHECK(sink.motors.size() == 2U);
}

TEST_CASE("feedback patterns stay within design bounds")
{
    constexpr auto kCueCount = static_cast<std::size_t>(machine::FeedbackCueId::Count);
    for (std::size_t i = 0U; i < kCueCount; ++i)
    {
        const auto cue = static_cast<machine::FeedbackCueId>(i);
        const auto pattern = engine::GetFeedbackPattern(cue);
        CHECK(pattern.priority >= 1U);
        CHECK(pattern.priority <= 8U);
        CHECK(pattern.cooldown_ms >= 10U);
        CHECK(!pattern.steps.empty());
        CHECK(pattern.steps.size() <= 3U);
        std::uint32_t total_ms = 0U;
        for (const auto& step : pattern.steps)
        {
            CHECK(step.ms >= 10U);
            CHECK(step.ms <= 500U);
            CHECK(step.low >= 0.0F);
            CHECK(step.low <= 1.0F);
            CHECK(step.high >= 0.0F);
            CHECK(step.high <= 1.0F);
            CHECK(step.trigger_left >= 0.0F);
            CHECK(step.trigger_left <= 1.0F);
            CHECK(step.trigger_right >= 0.0F);
            CHECK(step.trigger_right <= 1.0F);
            CHECK(step.shake_amp >= 0.0F);
            CHECK(step.shake_amp <= 2.4F);
            total_ms += step.ms;
        }
        CHECK(total_ms <= 500U);
    }
}

TEST_CASE("feedback heavy event envelopes release and distinguish direction")
{
    constexpr std::array kCues = {
        machine::FeedbackCueId::HeavyHit,        machine::FeedbackCueId::Crit,
        machine::FeedbackCueId::OutgoingCrit,    machine::FeedbackCueId::IncomingCrit,
        machine::FeedbackCueId::DragonShift,     machine::FeedbackCueId::BossRoar,
        machine::FeedbackCueId::PartyKO,         machine::FeedbackCueId::Defeat,
        machine::FeedbackCueId::FishingLineSnap,
    };
    for (const auto cue : kCues)
    {
        const auto pattern = engine::GetFeedbackPattern(cue);
        float peak_low = 0.0F;
        float peak_shake = 0.0F;
        for (const auto& step : pattern.steps)
        {
            peak_low = std::max(peak_low, step.low);
            peak_shake = std::max(peak_shake, step.shake_amp);
        }
        CHECK(pattern.steps.size() >= 2U);
        CHECK(pattern.steps.back().low < peak_low);
        CHECK(pattern.steps.back().shake_amp < peak_shake);
    }

    const auto outgoing = engine::GetFeedbackPattern(machine::FeedbackCueId::OutgoingCrit);
    const auto incoming = engine::GetFeedbackPattern(machine::FeedbackCueId::IncomingCrit);
    CHECK(outgoing.steps.front().trigger_right > outgoing.steps.front().trigger_left);
    CHECK(incoming.steps.front().trigger_left > incoming.steps.front().trigger_right);
    CHECK(outgoing.steps.front().low != incoming.steps.front().low);
}

TEST_CASE("feedback battle punctuation priority")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    // Encounter (field, pri 5) must not swallow BattleStart (pri 6).
    CHECK(engine::GetFeedbackPattern(machine::FeedbackCueId::BattleStart).priority >
          engine::GetFeedbackPattern(machine::FeedbackCueId::Encounter).priority);
    CHECK(engine::GetFeedbackPattern(machine::FeedbackCueId::PartyKO).priority >
          engine::GetFeedbackPattern(machine::FeedbackCueId::IncomingCrit).priority);
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Encounter), 100U));
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::BattleStart), 105U));
    CHECK(mixer.ActivePriority() ==
          engine::GetFeedbackPattern(machine::FeedbackCueId::BattleStart).priority);
    CHECK(sink.motors.size() == 2U);
}

TEST_CASE("feedback screen shake is bounded and decays")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 0, .screen_shake = 100});
    const auto magnitude = [&sink]
    { return std::max(std::fabs(sink.last_shake.first), std::fabs(sink.last_shake.second)); };

    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Defeat), 1000U));
    CHECK(magnitude() > 0.0F);
    CHECK(magnitude() <= 2.4F + 0.0001F);
    mixer.Step(1100U);
    CHECK(magnitude() <= 0.91F);
    mixer.Step(1240U);
    CHECK(magnitude() <= 0.26F);
    mixer.Step(1310U);
    CHECK(!mixer.IsActive());
    CHECK(sink.last_shake.first == 0.0F);
    CHECK(sink.last_shake.second == 0.0F);
}

TEST_CASE("feedback custom rumble is rate limited and capped")
{
    SpyFeedbackSink sink;
    engine::CFeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(engine::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    CHECK(mixer.TriggerCustom(0.50F, 0.50F, 3000U, 6U, 100U));
    CHECK(sink.motors.size() == 1U);
    CHECK(sink.motors[0].ms == 2000U);
    mixer.Step(2100U);
    CHECK(!mixer.IsActive());
    CHECK(mixer.TriggerCustom(0.40F, 0.40F, 10U, 6U, 2105U));
    CHECK(!mixer.TriggerCustom(0.40F, 0.40F, 10U, 6U, 2110U));
    CHECK(mixer.TriggerCustom(0.40F, 0.40F, 10U, 6U, 2122U));
    CHECK(sink.motors.size() == 3U);
}
