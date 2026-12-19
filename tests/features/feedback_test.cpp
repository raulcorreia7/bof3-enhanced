#include "engine/feedback/feedback.h"

#include <cmath>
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
    CHECK(sink.motors.size() == 2U);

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

    // DragonShift: 120ms step 0 -> 240ms step 1 -> stop at 360ms.
    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::DragonShift), 1000U));
    CHECK(sink.motors.size() == 1U);
    CHECK(sink.motors[0].ms == 120U);
    CHECK((sink.last_shake.first != 0.0F || sink.last_shake.second != 0.0F));

    mixer.Step(1119U);
    CHECK(sink.motors.size() == 1U);
    mixer.Step(1120U);
    CHECK(sink.motors.size() == 2U);
    CHECK(sink.motors[1].ms == 240U);
    mixer.Step(1360U);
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
    CHECK(!mixer.Trigger(MakeEvent(machine::FeedbackCueId::UiConfirm), 0U));
    CHECK(sink.motors.empty());

    CHECK(mixer.Trigger(MakeEvent(machine::FeedbackCueId::Crit), 100U));
    CHECK(sink.motors.size() == 1U);
    // Crit low=0.90 scaled by 0.50 -> ~29491.
    CHECK(sink.motors[0].low == static_cast<std::uint16_t>(std::lround(0.90F * 0.50F * 65535.0F)));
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
