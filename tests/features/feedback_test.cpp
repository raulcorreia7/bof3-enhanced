#include "engine/data/data_loaders.h"
#include "engine/feedback/feedback.h"
#include "sdk/runtime/encounter_tier_overrides.h"
#include "sdk/runtime/feedback.h"
#if defined(ENGINE_TEXTURE_PACK)
  #include "../test_util.h"
  #include "engine/feedback/spell_playback.h"
  #include "engine/media/spell_recipe.h"
  #include "engine/media/textures.h"
#endif
#if defined(ENGINE_HAS_SDL)
  #include "compat/psx/gpu/scene.h"
  #include "engine/features/registry.h"
  #include "engine/feedback/mechanic_catalog.h"
  #include "engine/feedback/visual_feedback.h"
  #include "engine/platform/video/render_overrides.h"
  #include "engine/platform/video/video.h"
  #include "engine/platform/video/visual_fx_system.h"
  #include "engine/platform/video/weather_particles.h"
  #include "engine/settings/options.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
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

class SpyFeedbackSink final : public runtime::IFeedbackSink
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

    void SetAudioDuckGain(float gain) noexcept override { last_duck_gain = gain; }

    void StopAll() noexcept override
    {
        ++stops;
        last_shake = {0.0F, 0.0F};
        last_duck_gain = 1.0F;
    }

    void Clear()
    {
        motors.clear();
        triggers.clear();
        shakes.clear();
        stops = 0;
        last_shake = {0.0F, 0.0F};
        last_duck_gain = 1.0F;
    }

    std::vector<MotorCall> motors;
    std::vector<TriggerCall> triggers;
    std::vector<std::pair<float, float>> shakes;
    std::pair<float, float> last_shake{0.0F, 0.0F};
    float last_duck_gain = 1.0F;
    int stops = 0;
};

runtime::FeedbackEvent MakeEvent(runtime::FeedbackCueID cue, float intensity = 1.0F,
                                 std::uint8_t style = 0U)
{
    return runtime::FeedbackEvent{
        .cue = cue,
        .category = runtime::GetFeedbackPattern(cue).category,
        .style = style,
        .intensity = intensity,
    };
}

} // namespace

TEST_CASE("feedback priority and preemption")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UICursorMove), 100U));
    CHECK(mixer.ActivePriority() == 1U);
    CHECK(sink.motors.size() == 1U);

    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::PartyKO), 105U));
    CHECK(mixer.ActivePriority() == 7U);
    CHECK(sink.motors.size() == 2U);

    CHECK(!mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UICursorMove), 160U));
    CHECK(mixer.ActivePriority() == 7U);
    CHECK(sink.motors.size() >= 2U);

    mixer.Step(105U + 250U);
    CHECK(!mixer.IsActive());
    CHECK(sink.stops == 1);
}

TEST_CASE("feedback cooldown and rate limiting")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    int accepted = 0;
    for (std::uint64_t t = 0U; t <= 20U; t += 2U)
    {
        if (mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UICursorMove), t))
        {
            ++accepted;
        }
        mixer.Step(t);
    }
    CHECK(accepted == 1);
    CHECK(sink.motors.size() == 1U);

    mixer.Step(25U);
    CHECK(!mixer.IsActive());
    CHECK(!mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UICursorMove), 30U));
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UICursorMove), 50U));
    CHECK(sink.motors.size() == 2U);
}

TEST_CASE("feedback multi-step envelopes and shake decay")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});

    // DragonShift: 6-step rising ramp -> climactic peak -> decay (500ms cooldown, 605ms total).
    CHECK(runtime::GetFeedbackPattern(runtime::FeedbackCueID::DragonShift).cooldown_ms == 500U);
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::DragonShift), 1000U));
    CHECK(sink.motors.size() == 1U);
    CHECK(sink.motors[0].ms == 100U);
    CHECK((sink.last_shake.first != 0.0F || sink.last_shake.second != 0.0F));

    mixer.Step(1099U);
    CHECK(sink.motors.size() == 1U);
    mixer.Step(1100U);
    CHECK(sink.motors.size() == 2U);
    CHECK(sink.motors[1].ms == 100U);
    mixer.Step(1200U);
    CHECK(sink.motors.size() == 3U);
    CHECK(sink.motors[2].ms == 100U);
    mixer.Step(1300U);
    CHECK(sink.motors.size() == 4U);
    CHECK(sink.motors[3].ms == 85U);
    mixer.Step(1385U);
    CHECK(sink.motors.size() == 5U);
    CHECK(sink.motors[4].ms == 120U);
    mixer.Step(1505U);
    CHECK(sink.motors.size() == 6U);
    CHECK(sink.motors[5].ms == 100U);
    mixer.Step(1605U);
    CHECK(!mixer.IsActive());
    CHECK(sink.last_shake.first == 0.0F);
    CHECK(sink.last_shake.second == 0.0F);
    CHECK(sink.stops == 1);

    // UIError: 40ms -> 30ms silent -> 50ms -> stop at 120ms.
    sink.Clear();
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UIError), 2000U));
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
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);

    mixer.Configure(runtime::FeedbackSettings{
        .master_strength = 50,
        .screen_shake = 0,
        .combat = true,
        .field = true,
        .menu_ui = false,
    });
    CHECK((mixer.ActiveCategoryMask() & runtime::kFeedbackMaskMenuUI) == 0U);
    CHECK((mixer.ActiveCategoryMask() & runtime::kFeedbackMaskMod) != 0U);
    CHECK(!mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UIConfirm), 0U));
    CHECK(sink.motors.empty());

    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::IncomingCrit), 100U));
    CHECK(sink.motors.size() == 1U);
    // IncomingCrit first-step low=0.88 scaled by 0.50 -> ~28835.
    CHECK(sink.motors[0].low == static_cast<std::uint16_t>(std::lround(0.88F * 0.50F * 65535.0F)));
    CHECK(sink.last_shake.first == 0.0F);
    CHECK(sink.last_shake.second == 0.0F);

    sink.Clear();
    mixer.Configure(runtime::FeedbackSettings{
        .master_strength = 0,
        .screen_shake = 100,
        .combat = true,
        .field = true,
        .menu_ui = true,
    });
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::IncomingCrit), 500U));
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
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);

    mixer.Configure(runtime::FeedbackSettings{.master_strength = 0, .screen_shake = 0});
    CHECK(mixer.ActiveCategoryMask() == 0U);
    CHECK(!mixer.Preview(0U));
    CHECK(sink.motors.empty());

    sink.Clear();
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 60, .screen_shake = 0});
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

TEST_CASE("feedback same-priority combat hit preemption")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    // OutgoingHit: pri 4, cooldown 100ms, duration 70ms.
    CHECK(runtime::GetFeedbackPattern(runtime::FeedbackCueID::OutgoingHit).cooldown_ms >= 100U);
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit), 100U));
    CHECK(sink.motors.size() == 1U);

    // Before cooldown (< 100ms), both same-cue and peer same-priority hit are blocked.
    CHECK(!mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit), 130U));
    CHECK(!mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit), 199U));
    CHECK(sink.motors.size() == 1U);

    // At 100ms elapsed (cooldown met), OutgoingHit triggers cleanly.
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit), 200U));
    CHECK(sink.motors.size() == 2U);
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit), 300U));
    CHECK(sink.motors.size() == 3U);

    // Non-combat-hit same-priority cues still do not preempt active envelopes.
    mixer.Step(500U);
    CHECK(!mixer.IsActive());
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UISave), 500U));
    CHECK(!mixer.Trigger(MakeEvent(runtime::FeedbackCueID::UIMasterQuit), 650U));
}

TEST_CASE("feedback heartbeat anti-fatigue cooldown")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    CHECK(runtime::GetFeedbackPattern(runtime::FeedbackCueID::Heartbeat).cooldown_ms == 1800U);
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::Heartbeat), 1000U));
    CHECK(sink.motors.size() == 1U);

    mixer.Step(1300U);
    CHECK(!mixer.IsActive());
    CHECK(!mixer.Trigger(MakeEvent(runtime::FeedbackCueID::Heartbeat), 2799U));
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::Heartbeat), 2800U));
    CHECK(sink.motors.size() == 2U);
}

TEST_CASE("feedback heavy event envelopes release and distinguish direction")
{
    constexpr std::array kCues = {
        runtime::FeedbackCueID::OutgoingCrit,    runtime::FeedbackCueID::IncomingCrit,
        runtime::FeedbackCueID::DragonShift,     runtime::FeedbackCueID::BossRoar,
        runtime::FeedbackCueID::PartyKO,         runtime::FeedbackCueID::Defeat,
        runtime::FeedbackCueID::FishingLineSnap,
    };
    for (const auto cue : kCues)
    {
        const auto pattern = runtime::GetFeedbackPattern(cue);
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

    const auto outgoing = runtime::GetFeedbackPattern(runtime::FeedbackCueID::OutgoingCrit);
    const auto incoming = runtime::GetFeedbackPattern(runtime::FeedbackCueID::IncomingCrit);
    CHECK(outgoing.steps.front().trigger_right > outgoing.steps.front().trigger_left);
    CHECK(incoming.steps.front().trigger_left > incoming.steps.front().trigger_right);
    CHECK(outgoing.steps.front().low != incoming.steps.front().low);
}

TEST_CASE("feedback battle punctuation priority")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    // Encounter (field, pri 5) must not swallow BattleStart (pri 6).
    CHECK(runtime::GetFeedbackPattern(runtime::FeedbackCueID::BattleStart).priority >
          runtime::GetFeedbackPattern(runtime::FeedbackCueID::Encounter).priority);
    CHECK(runtime::GetFeedbackPattern(runtime::FeedbackCueID::PartyKO).priority >
          runtime::GetFeedbackPattern(runtime::FeedbackCueID::IncomingCrit).priority);
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::Encounter), 100U));
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::BattleStart), 105U));
    CHECK(mixer.ActivePriority() ==
          runtime::GetFeedbackPattern(runtime::FeedbackCueID::BattleStart).priority);
    CHECK(sink.motors.size() == 2U);
}

TEST_CASE("feedback screen shake is bounded and decays")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 0, .screen_shake = 100});
    const auto magnitude = [&sink]
    { return std::max(std::fabs(sink.last_shake.first), std::fabs(sink.last_shake.second)); };

    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::Defeat), 1000U));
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
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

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

#if defined(ENGINE_TEXTURE_PACK)
namespace
{
struct SpellPack
{
    test_util::ScopedTempDir pack{"spell-events"};

    SpellPack()
    {
        const auto path = pack.path() / "assets/spells/bmagic_381.vfx.toml";
        CHECK(test_util::WriteText(path, R"(schema=1
duration_ms=300
replace_base=true
[[phases]]
id="cast"
trigger="cast_start"
start_ms=50
light={color=[1,0.6,0.4],radius=40,intensity=0.1}
[[phases]]
id="hit"
trigger="impact"
light={color=[1,0.4,0.2],radius=60,intensity=0.15}
)"));
        platform::gfx::SetTextureSource(
            runtime::CreateTextureSource({}, false, std::array{pack.path()}));
        platform::gfx::SetRenderImpulsesEnabled(true);
        platform::gfx::ClearRenderLightImpulses();
    }

    ~SpellPack()
    {
        platform::gfx::SetTextureSource(nullptr);
        platform::gfx::ClearRenderLightImpulses();
    }
};
} // namespace

TEST_CASE(
    "spell playback binds a delayed module only to its live cast and limits overlapping pulses")
{
    const SpellPack pack;
    runtime::SpellPlayback spells;
    platform::gfx::SpellSource source{.revision = 1, .ability = 92, .module = 381, .battle = true};
    runtime::FeedbackEvent event{
        .spell_id = 91, .screen_x = 80, .screen_y = 90, .origin_x = 200, .origin_y = 124};
    constexpr runtime::SpellOutput visual{.lights = true};
    spells.Begin(0, source);
    CHECK_FALSE(spells.Trigger(event));
    source.ability = 91;
    spells.Begin(10, source);
    spells.Step(visual);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0);
    spells.Begin(13, source);
    spells.Step(visual);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1);
    event.cue = runtime::FeedbackCueID::SpellImpact;
    source.module = 0;
    spells.Begin(14, source);
    for (unsigned target = 0; target < 5; ++target)
    {
        CHECK(spells.Trigger(event));
    }
    spells.Step(visual);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 3);
    platform::gfx::ClearRenderLightImpulses();
    spells.Begin(72, source);
    CHECK(spells.Trigger(event));
    spells.Step(visual);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0);
    spells.Begin(73, source);
    CHECK(spells.Trigger(event));
    spells.Step(visual);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1);
    ++source.revision;
    spells.Begin(74, source);
    CHECK_FALSE(spells.Trigger(event));
}

TEST_CASE("spell playback keeps due hits in a cast change and scopes the module to one action")
{
    const SpellPack pack;
    runtime::SpellPlayback spells;
    platform::gfx::SpellSource source{.ability = 91, .module = 381, .battle = true};
    runtime::FeedbackEvent cast{.spell_id = 91, .screen_x = 80, .screen_y = 90};
    spells.Begin(0, source);
    CHECK(spells.Trigger(cast));

    source.module = 0;
    spells.Begin(1, source);
    auto hit = cast;
    hit.cue = runtime::FeedbackCueID::Heal;
    hit.combo_step = 1;
    hit.actor_slot = 0;
    CHECK(spells.Trigger(hit));
    hit.actor_slot = 1;
    CHECK(spells.Trigger(hit));
    // An item can restore HP with the same ability ID and no cast cue.
    hit.combo_step = 2;
    CHECK_FALSE(spells.Trigger(hit));

    cast.spell_id = 92;
    CHECK_FALSE(spells.Trigger(cast));
    spells.Step({.lights = true});
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 2);
    spells.Begin(4, source);
    spells.Step({.lights = true});
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 2);
}

TEST_CASE("spell playback rewinds capture flashes independently of the live safety window")
{
    const SpellPack pack;
    runtime::SpellPlayback spells;
    constexpr platform::gfx::SpellSource source{
        .ability = 91, .module = 381, .pal = true, .battle = true};
    constexpr runtime::FeedbackEvent hit{
        .cue = runtime::FeedbackCueID::SpellImpact, .spell_id = 91, .screen_x = 80, .screen_y = 90};
    constexpr std::size_t limit = runtime::SpellAbi::kFlashesPerSecond;
    const auto pulses = [&](std::uint64_t tick, const runtime::SpellOutput& output)
    {
        platform::gfx::ClearRenderLightImpulses();
        spells.Begin(tick, source);
        for (std::size_t i = 0; i < limit; ++i)
        {
            (void)spells.Trigger(hit);
        }
        spells.Step(output);
        return platform::gfx::ActiveRenderLightImpulseCount();
    };

    constexpr runtime::SpellOutput capture{.lights = true};
    CHECK(pulses(6000, capture) == limit);
    CHECK(pulses(60, capture) == limit);
    CHECK(pulses(60, capture) == 0U);
    spells.Reset();
    CHECK(pulses(60, capture) == 0U);
    CHECK(pulses(109, capture) == 0U);
    CHECK(pulses(110, capture) == limit);
    spells.Reset();
    CHECK(pulses(10, capture) == limit);

    runtime::FeedbackMixer mixer;
    runtime::SpellOutput live{.mixer = &mixer, .now_ms = 200, .lights = true};
    CHECK(pulses(10, live) == limit);
    spells.Reset();
    live.now_ms = 1199;
    CHECK(pulses(1, live) == 0U);
    live.now_ms = 1200;
    CHECK(pulses(1, live) == limit);

    platform::gfx::SetRenderImpulsesEnabled(false);
    CHECK(pulses(1, capture) == 0U);
    platform::gfx::SetRenderImpulsesEnabled(true);
    CHECK(pulses(1, capture) == limit);
}

TEST_CASE("spell recipes patch named phases without confusing ability and module ids")
{
    constexpr std::string_view key = "ability_091";
    CHECK((runtime::ParseSpellKey(key) == runtime::SpellKey{91U, true}));
    CHECK((runtime::ParseSpellKey("bmagic_091") == runtime::SpellKey{91U, false}));
    for (std::string_view invalid :
         {"ability_000", "bmagic_0", "magic_091", "ability_-1", "bmagic_65536", "ability_91a"})
    {
        CAPTURE(invalid);
        CHECK_FALSE(runtime::ParseSpellKey(invalid).has_value());
    }

    runtime::SpellRecipe recipe;
    CHECK(runtime::MergeSpellRecipe(key, R"(schema=1
id='ability_091'
duration_ms=450
[[phases]]
id='windup'
trigger='cast_start'
end_ms=120
camera={trauma=0.1}
[[phases]]
id='spark'
trigger='impact'
particles={preset='flame_cinder',count=2}
feedback={hitstop_ms=350,audio_duck_db=-6}
)",
                                    recipe));
    CHECK(runtime::MergeSpellRecipe(key, R"(schema=1
cancel_on_next_cast=false
[[phases]]
id='spark'
particle_count=4
)",
                                    recipe));
    CHECK_FALSE(recipe.cancel_on_next_cast);
    CHECK(recipe.phases.size() == 2U);
    if (recipe.phases.size() != 2U)
    {
        return;
    }
    const auto& windup = recipe.phases.front().params;
    CHECK(windup.trigger == BOF3_VFX_TRIGGER_CAST_START);
    CHECK(windup.duration_ms == 120U);
    CHECK(windup.camera_trauma == doctest::Approx(0.1F));
    const auto& spark = recipe.phases.back();
    CHECK(spark.id == "spark");
    CHECK(spark.particle_kind == platform::gfx::ParticleKind::FlameCinder);
    CHECK(spark.params.trigger == BOF3_VFX_TRIGGER_IMPACT);
    CHECK(spark.params.emitter_kind == BOF3_VFX_EMITTER_SDF);
    CHECK(spark.params.particle_count == 4U);
    CHECK(spark.params.hitstop_ms == BOF3_VFX_DEFAULT_MAX_HITSTOP_MS);
    CHECK(spark.params.audio_duck_db == -6.0F);

    CHECK(runtime::MergeSpellRecipe(key,
                                    "schema=1\ninherit=false\n[[phases]]\nid='soft'\n"
                                    "duration_ms=80\nhitstop_ms=20",
                                    recipe));
    CHECK(recipe.phases.size() == 1U);
    CHECK(recipe.duration_ms == 80U);
    CHECK(recipe.cancel_on_next_cast);
}

TEST_CASE("invalid spell overlays preserve prior phases and flags")
{
    constexpr std::string_view key = "bmagic_381";
    runtime::SpellRecipe recipe;
    CHECK(runtime::MergeSpellRecipe(key,
                                    "schema=1\n[[phases]]\nid='hit'\nduration_ms=300\n"
                                    "hitstop_ms=40",
                                    recipe));
    CHECK_FALSE(runtime::MergeSpellRecipe(key, "schema=1\nid='ability_381'", recipe));
    CHECK_FALSE(runtime::MergeSpellRecipe(key, "schema=2\nreplace_base=true", recipe));
    const std::string patch = "schema=1\nreplace_base=true\n[[phases]]\nid='hit'\n"
                              "hitstop_ms=10\n[[phases]]\nid='tail'\naudio_duck_db=-6\n";
    for (const auto* bad : {
             "trigger='unknown'",
             "start_ms=50\nend_ms=50",
             "duration_ms=301",
             "duration_ms=1.5",
             "hitstop_ms=351",
             "camera_trauma=nan",
             "camera_trauma=0.2\ncamera={trauma=0.1}",
             "feedback={rumble_ms=60,rumble_low=1.1}",
             "light_color_rgb=[1,-0.1,0]",
             "light={color=[1,0.5,0.2],radius=32,intensity=0.181}",
             "particles={preset='missing',count=1}",
             "particles={preset='ember',count=65}",
             "particles={preset='ember',count=1}\nemitter_kind='ribbon'",
             "shader='custom.slang'",
             "[[phases]]\nid='hit'",
         })
    {
        CAPTURE(std::string_view{bad});
        CHECK_FALSE(runtime::MergeSpellRecipe(key, patch + bad, recipe));
    }
    CHECK_FALSE(recipe.replace_base);
    CHECK(recipe.phases.size() == 1U);
    if (!recipe.phases.empty())
    {
        CHECK(recipe.phases.front().params.hitstop_ms == 40U);
    }
}

TEST_CASE("spell budgets apply across phases and rolling seconds per trigger")
{
    constexpr std::string_view key = "ability_091";
    constexpr std::array starts = {100U, 800U, 400U, 1100U};
    std::string text = "schema=1\nduration_ms=1500\n";
    for (std::size_t i = 0; i < BOF3_VFX_DEFAULT_MAX_PARTICLES / 64U; ++i)
    {
        text += "[[phases]]\nid='burst" + std::to_string(i) +
                "'\ntrigger='impact'\n"
                "duration_ms=10\nparticles={preset='ember',count=64}\n";
        if (i < starts.size())
        {
            text += "start_ms=" + std::to_string(starts[i]) +
                    "\nlight={color=[1,0.5,0.2],radius=32,intensity=0.18}\n";
        }
    }
    runtime::SpellRecipe recipe;
    CHECK(runtime::MergeSpellRecipe(key, text, recipe));
    CHECK_FALSE(runtime::MergeSpellRecipe(key,
                                          "schema=1\n[[phases]]\nid='extra'\n"
                                          "particles={preset='ember',count=1}",
                                          recipe));
    const std::string earlier = "schema=1\n[[phases]]\nid='burst3'\nstart_ms=1099\n";
    CHECK_FALSE(runtime::MergeSpellRecipe(key, earlier, recipe));
    CHECK(runtime::MergeSpellRecipe(key, earlier + "trigger='aura'", recipe));
}
#endif

TEST_CASE("authored spell phases release their motors and music independently")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure({.master_strength = 50, .screen_shake = 100, .audio_ducking = true});
    CHECK_FALSE(mixer.TriggerSpell({}, 0U));
    CHECK(sink.motors.empty());
    CHECK(sink.shakes.empty());

    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::SpellImpact), 0U));
    CHECK(mixer.TriggerSpell({.camera_trauma = 1.0F,
                              .rumble_low = 0.5F,
                              .rumble_ms = 150U,
                              .audio_duck_db = -6.0F,
                              .duration_ms = 800U},
                             0U));
    CHECK(sink.motors.size() == 2U);
    CHECK_FALSE(sink.triggers.empty());
    if (sink.motors.empty() || sink.triggers.empty())
    {
        return;
    }
    CHECK(sink.triggers.back().ms == 55U);
    CHECK(sink.motors.back().low == 16384U);
    CHECK(sink.motors.back().ms == 150U);
    mixer.Step(50U);
    const auto bed_gain = sink.last_duck_gain;
    CHECK(bed_gain == doctest::Approx(0.501187F));
    CHECK(std::abs(sink.last_shake.first) > 0.0F);

    // A sub-34 ms low pulse moves to the high motor without replacing the held low.
    CHECK(mixer.TriggerSpell(
        {.rumble_low = 1.0F, .rumble_ms = 17U, .audio_duck_db = -20.0F, .duration_ms = 100U}, 50U));
    CHECK(sink.motors.back().low == 16384U);
    CHECK(sink.motors.back().high == 32768U);
    mixer.Step(67U);
    CHECK(sink.motors.back().low == 16384U);
    const auto impact = runtime::GetFeedbackPattern(runtime::FeedbackCueID::SpellImpact);
    const auto resumed = std::lround(impact.steps[1].high * 0.5F * 65535.0F);
    CHECK(sink.motors.back().high == static_cast<std::uint16_t>(resumed));
    mixer.Step(100U);
    CHECK(sink.last_duck_gain == doctest::Approx(0.1F));
    mixer.Step(150U);
    CHECK(sink.motors.back().low == 0U);
    CHECK(sink.last_duck_gain == doctest::Approx(0.1F));
    mixer.Step(700U);
    CHECK(sink.last_duck_gain == bed_gain);
    CHECK(std::abs(sink.last_shake.first) <= 2.4F / 64.0F);
    mixer.Step(1350U);
    CHECK_FALSE(mixer.IsActive());
    CHECK(sink.last_duck_gain == 1.0F);
    CHECK(sink.last_shake.first == 0.0F);
}

TEST_CASE("spell feedback respects independent output settings and combat gating")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    constexpr runtime::SpellFeedback kPhase{.camera_trauma = 0.8F,
                                            .rumble_high = 1.0F,
                                            .rumble_ms = 80U,
                                            .audio_duck_db = -12.0F,
                                            .duration_ms = 100U};
    mixer.Configure({.combat = false, .audio_ducking = true});
    CHECK_FALSE(mixer.TriggerSpell(kPhase, 0U));
    mixer.Configure({.audio_ducking = true});
    CHECK(mixer.TriggerSpell(kPhase, 0U));
    mixer.Step(50U);
    CHECK(sink.last_duck_gain == doctest::Approx(0.251189F));
    CHECK(sink.shakes.empty());
    CHECK(sink.motors.empty());
    mixer.Configure({.screen_shake = 100});
    CHECK(sink.last_duck_gain == 1.0F);
    CHECK(mixer.TriggerSpell(kPhase, 100U));
    mixer.Step(115U);
    CHECK(std::abs(sink.last_shake.first) > 0.0F);
    CHECK(sink.motors.empty());
    mixer.StopAll();
    CHECK(sink.last_shake.first == 0.0F);
    CHECK_FALSE(mixer.IsActive());
}

TEST_CASE("feedback spell cast does not swallow same-tick outgoing hit")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    CHECK(runtime::GetFeedbackPattern(runtime::FeedbackCueID::SpellCast).priority == 3U);
    CHECK(runtime::GetFeedbackPattern(runtime::FeedbackCueID::OutgoingHit).priority == 4U);

    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::SpellCast), 100U));
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit), 100U));
    CHECK(mixer.ActivePriority() == 4U);
    CHECK(sink.motors.size() == 2U);
    CHECK(sink.motors[1].low == static_cast<std::uint16_t>(std::lround(0.42F * 65535.0F)));
}

TEST_CASE("feedback rapid multi-hit combo escalates intensity")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit, 0.50F), 100U));
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit, 0.50F), 200U));
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit, 0.50F), 300U));

    CHECK(sink.motors.size() == 3U);
    if (sink.motors.size() < 3U)
    {
        return;
    }
    CHECK(sink.motors[0].low == static_cast<std::uint16_t>(std::lround(0.42F * 0.50F * 65535.0F)));
    CHECK(sink.motors[1].low == static_cast<std::uint16_t>(std::lround(0.42F * 0.58F * 65535.0F)));
    CHECK(sink.motors[2].low == static_cast<std::uint16_t>(std::lround(0.42F * 0.66F * 65535.0F)));
    CHECK(sink.motors[1].low > sink.motors[0].low);
    CHECK(sink.motors[2].low > sink.motors[1].low);
}

TEST_CASE("feedback two-channel bed resumes after foreground impact")
{
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

    // SpellCast runs on bed (130ms: low=0.26, high=0.48).
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::SpellCast), 100U));
    CHECK(sink.motors.size() == 1U);
    if (sink.motors.empty())
    {
        return;
    }
    const auto bed_low = static_cast<std::uint16_t>(std::lround(0.26F * 65535.0F));
    const auto bed_high = static_cast<std::uint16_t>(std::lround(0.48F * 65535.0F));
    CHECK(sink.motors[0].low == bed_low);
    CHECK(sink.motors[0].high == bed_high);

    // OutgoingHit runs on impact (36ms + 34ms = 70ms, ending at 170ms) without blocking or
    // killing SpellCast (ending at 230ms).
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit), 100U));
    CHECK(sink.motors.size() == 2U);
    if (sink.motors.size() < 2U)
    {
        return;
    }
    CHECK(sink.motors[1].low == static_cast<std::uint16_t>(std::lround(0.42F * 65535.0F)));
    CHECK(sink.motors[1].high == bed_high);
    CHECK(sink.stops == 0);

    // Impact advances to release step at 136ms; composite drops back to bed levels.
    mixer.Step(136U);
    CHECK(mixer.IsActive());
    CHECK(sink.stops == 0);
    CHECK(sink.motors.back().low == bed_low);
    CHECK(sink.motors.back().high == bed_high);

    // Impact expires at 170ms; SpellCast bed remains active with no StopAll().
    mixer.Step(170U);
    CHECK(mixer.IsActive());
    CHECK(mixer.ActivePriority() == 3U);
    CHECK(sink.stops == 0);

    // SpellCast bed finishes at 230ms.
    mixer.Step(230U);
    CHECK(!mixer.IsActive());
    CHECK(sink.stops == 1);
}

TEST_CASE("feedback elemental and spell-type flavor profiles differentiate feel")
{
    auto run_cast = [](std::uint8_t style)
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});
        CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::SpellCast, 0.70F, style), 100U));
        CHECK(sink.motors.size() == 1U);
        if (sink.motors.empty())
        {
            return std::pair{decltype(sink.motors)::value_type{}, 0.0F};
        }
        const float mag =
            std::max(std::fabs(sink.last_shake.first), std::fabs(sink.last_shake.second));
        return std::pair{sink.motors[0], mag};
    };

    const auto [default_motor, default_shake] = run_cast(0U);
    const auto [earth_motor, earth_shake] =
        run_cast(runtime::MakeFeedbackStyle(runtime::FeedbackFlavor::Earth));
    const auto [frost_motor, frost_shake] =
        run_cast(runtime::MakeFeedbackStyle(runtime::FeedbackFlavor::Frost));
    const auto [elec_motor, elec_shake] =
        run_cast(runtime::MakeFeedbackStyle(runtime::FeedbackFlavor::Electric));
    const auto [breath_motor, breath_shake] =
        run_cast(runtime::MakeFeedbackStyle(runtime::FeedbackFlavor::Breath));
    const auto [heavy_motor, heavy_shake] =
        run_cast(runtime::MakeFeedbackStyle(runtime::FeedbackFlavor::HeavyVisual));
    (void)default_shake;
    (void)elec_shake;

    // Neutral style == 0 matches exact unmodulated SpellCast output.
    const float base_scale = 0.70F;
    CHECK(default_motor.low ==
          static_cast<std::uint16_t>(std::lround(0.26F * base_scale * 65535.0F)));
    CHECK(default_motor.high ==
          static_cast<std::uint16_t>(std::lround(0.48F * base_scale * 65535.0F)));

    // Earth emphasizes bass and shake; Frost/Electric emphasize high motor.
    const float earth_ratio =
        static_cast<float>(earth_motor.low) / std::max<float>(1.0F, earth_motor.high);
    const float frost_ratio =
        static_cast<float>(frost_motor.low) / std::max<float>(1.0F, frost_motor.high);
    const float elec_ratio =
        static_cast<float>(elec_motor.low) / std::max<float>(1.0F, elec_motor.high);
    CHECK(earth_ratio > frost_ratio);
    CHECK(earth_ratio > elec_ratio);
    CHECK(earth_shake > frost_shake);
    CHECK(frost_motor.high > default_motor.high);
    CHECK(elec_motor.high > frost_motor.high);

    // Breath and HeavyVisual add bass weight and camera shake.
    CHECK(breath_motor.low > default_motor.low);
    CHECK(heavy_motor.low > default_motor.low);
    CHECK(breath_shake > frost_shake);
    CHECK(heavy_shake > frost_shake);
}

TEST_CASE("feedback boss and severe flags boost weight within shake ceiling")
{
    auto run_hit =
        [](runtime::FeedbackCueID cue, float intensity, std::uint8_t style, std::uint64_t t_ms)
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});
        CHECK(mixer.Trigger(MakeEvent(cue, intensity, style), t_ms));
        if (sink.motors.empty())
        {
            return std::pair{std::uint16_t{0U}, 0.0F};
        }
        const float mag =
            std::max(std::fabs(sink.last_shake.first), std::fabs(sink.last_shake.second));
        return std::pair{sink.motors.back().low, mag};
    };

    const auto [base_low, base_shake] =
        run_hit(runtime::FeedbackCueID::OutgoingHit, 0.50F, 0U, 100U);

    const std::uint8_t boss_severe = runtime::MakeFeedbackStyle(
        runtime::FeedbackFlavor::Earth, runtime::kFeedbackFlagBoss | runtime::kFeedbackFlagSevere);
    const auto [boosted_low, boosted_shake] =
        run_hit(runtime::FeedbackCueID::OutgoingHit, 0.50F, boss_severe, 100U);
    CHECK(boosted_low > base_low);
    CHECK(boosted_shake > base_shake);
    CHECK(boosted_shake <= 2.4F + 0.0001F);

    // Even Defeat (2.20F peak shake) combined with Breath + Boss + Severe stays <= 2.4F.
    const std::uint8_t max_style = runtime::MakeFeedbackStyle(
        runtime::FeedbackFlavor::Breath, runtime::kFeedbackFlagBoss | runtime::kFeedbackFlagSevere);
    const auto [defeat_low, defeat_shake] =
        run_hit(runtime::FeedbackCueID::Defeat, 1.0F, max_style, 1000U);
    (void)defeat_low;
    CHECK(defeat_shake > 0.0F);
    CHECK(defeat_shake <= 2.4F + 0.0001F);
}

TEST_CASE("feedback unknown flavor nibble falls back to default")
{
    auto run_hit = [](std::uint8_t style)
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});
        CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingHit, 0.60F, style), 100U));
        if (sink.motors.empty())
        {
            return std::pair{decltype(sink.motors)::value_type{}, std::pair{0.0F, 0.0F}};
        }
        return std::pair{sink.motors.back(), sink.last_shake};
    };

    const auto [base_motor, base_shake] = run_hit(0U);
    const auto [fallback_motor, fallback_shake] = run_hit(0x0FU);
    CHECK(fallback_motor.low == base_motor.low);
    CHECK(fallback_motor.high == base_motor.high);
    CHECK(fallback_shake.first == base_shake.first);
    CHECK(fallback_shake.second == base_shake.second);
}

TEST_CASE("feedback calibrated HP/AP/Regen, DragonShift, Parry/Block/Counter, and menu envelopes")
{
    // 1. DragonShift 6-step rising ramp -> climactic peak -> decay, ERM-safe, 500ms cooldown.
    const auto shift = runtime::GetFeedbackPattern(runtime::FeedbackCueID::DragonShift);
    CHECK(shift.cooldown_ms == 500U);
    CHECK(shift.steps.size() == 6U);
    for (const auto& s : shift.steps)
    {
        if (s.low > 0.0F)
        {
            CHECK(s.ms >= 34U);
        }
    }
    CHECK(shift.steps[0].low == doctest::Approx(0.20F));
    CHECK(shift.steps[3].low == doctest::Approx(1.00F));
    CHECK(shift.steps[3].ms == 85U);
    CHECK(shift.steps[5].low == doctest::Approx(0.25F));
    CHECK(shift.steps[5].ms == 100U);

    // 2. DragonRevert ERM-safe descending release.
    const auto revert = runtime::GetFeedbackPattern(runtime::FeedbackCueID::DragonRevert);
    CHECK(revert.cooldown_ms == 300U);
    CHECK(revert.steps.size() == 3U);
    for (const auto& s : revert.steps)
    {
        if (s.low > 0.0F)
        {
            CHECK(s.ms >= 34U);
        }
    }
    CHECK(revert.steps.front().low > revert.steps.back().low);

    // 3. Menu cursor micro-tick: <=20ms high-motor-only, cooldown >= 50ms.
    const auto cursor = runtime::GetFeedbackPattern(runtime::FeedbackCueID::UICursorMove);
    CHECK(cursor.cooldown_ms >= 50U);
    CHECK(cursor.steps.size() == 1U);
    CHECK(cursor.steps[0].low == 0.0F);
    CHECK(cursor.steps[0].high > 0.0F);
    CHECK(cursor.steps[0].ms <= 20U);

    // 4. HP Regen (passive Heal <= 0.65F, no spell/status): low-dominant warm swell, zero shake,
    // 600ms cooldown.
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});
        auto ev = MakeEvent(runtime::FeedbackCueID::Heal, 0.60F);
        CHECK(mixer.Trigger(ev, 1000U));
        CHECK(sink.motors.size() == 1U);
        CHECK(sink.motors[0].low > sink.motors[0].high);
        CHECK(sink.motors[0].ms == 68U);
        CHECK(sink.last_shake.first == 0.0F);
        CHECK(sink.last_shake.second == 0.0F);
        mixer.Step(1068U);
        CHECK(sink.motors.size() == 2U);
        CHECK(sink.motors[1].ms == 85U);
        mixer.Step(1153U);
        CHECK(sink.motors.size() == 3U);
        CHECK(sink.motors[2].ms == 68U);
        mixer.Step(1221U);
        CHECK(!mixer.IsActive());
        CHECK(!mixer.Trigger(ev, 1599U));
        CHECK(mixer.Trigger(ev, 1600U));
    }

    // 5. HP Gain / Heal (active Heal > 0.65F): ascending double-pulse, 180ms cooldown.
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});
        const auto heal_pat = runtime::GetFeedbackPattern(runtime::FeedbackCueID::Heal);
        CHECK(heal_pat.cooldown_ms == 180U);
        CHECK(heal_pat.steps.size() == 4U);
        CHECK(heal_pat.steps[0].ms == 34U);
        CHECK(heal_pat.steps[1].low == 0.0F);
        CHECK(heal_pat.steps[2].low > heal_pat.steps[0].low);
        CHECK(heal_pat.steps[2].ms == 50U);
        CHECK(heal_pat.steps[3].ms == 34U);
        auto ev = MakeEvent(runtime::FeedbackCueID::Heal, 1.0F);
        CHECK(mixer.Trigger(ev, 1000U));
        CHECK(sink.last_shake.first == 0.0F);
        CHECK(!mixer.Trigger(ev, 1179U));
        CHECK(mixer.Trigger(ev, 1180U));
    }

    // 6. AP Restore (Heal with status_mask == 2, even at regen intensity 0.60F): pure high-motor
    // + trigR, 90ms cooldown.
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});
        auto ev = MakeEvent(runtime::FeedbackCueID::Heal, 0.60F);
        ev.status_mask = 2U;
        CHECK(mixer.Trigger(ev, 1000U));
        CHECK(sink.motors[0].low == 0U);
        CHECK(sink.motors[0].high > 0U);
        CHECK(sink.triggers[0].right > 0U);
        CHECK(sink.triggers[0].left == 0U);
        CHECK(sink.last_shake.first == 0.0F);
        mixer.Step(1050U);
        CHECK(!mixer.Trigger(ev, 1089U));
        CHECK(mixer.Trigger(ev, 1090U));
    }

    // 7. AP Drain (PoisonTick with status_mask == 2): pure high-motor + trigL, 100ms cooldown.
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 100});
        auto ev = MakeEvent(runtime::FeedbackCueID::PoisonTick, 1.0F);
        ev.status_mask = 2U;
        CHECK(mixer.Trigger(ev, 1000U));
        CHECK(sink.motors[0].low == 0U);
        CHECK(sink.motors[0].high > 0U);
        CHECK(sink.triggers[0].left > 0U);
        CHECK(sink.triggers[0].right == 0U);
        mixer.Step(1060U);
        CHECK(!mixer.Trigger(ev, 1099U));
        CHECK(mixer.Trigger(ev, 1100U));
    }

    // 8. 3-tier HP Loss / Damage envelopes (Normal < Heavy < Crit), all cooldown >= 100ms, ERM
    // low >= 34ms.
    {
        auto peak_low = [](runtime::FeedbackEvent ev)
        {
            SpyFeedbackSink sink;
            runtime::FeedbackMixer mixer;
            mixer.SetSink(&sink);
            mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});
            CHECK(mixer.Trigger(ev, 1000U));
            return sink.motors.empty() ? std::uint16_t{0U} : sink.motors[0].low;
        };
        const auto norm = peak_low(MakeEvent(runtime::FeedbackCueID::IncomingHit, 0.80F));
        auto heavy_ev = MakeEvent(runtime::FeedbackCueID::IncomingHit, 0.80F);
        heavy_ev.damage_ratio = 0.50F;
        const auto heavy = peak_low(heavy_ev);
        const auto crit = peak_low(MakeEvent(runtime::FeedbackCueID::IncomingCrit, 0.80F));
        CHECK(heavy > norm);
        CHECK(crit > heavy);
        for (const auto cue :
             {runtime::FeedbackCueID::OutgoingHit, runtime::FeedbackCueID::IncomingHit,
              runtime::FeedbackCueID::OutgoingCrit, runtime::FeedbackCueID::IncomingCrit})
        {
            const auto pat = runtime::GetFeedbackPattern(cue);
            CHECK(pat.cooldown_ms >= 100U);
            for (const auto& s : pat.steps)
            {
                if (s.low > 0.0F)
                {
                    CHECK(s.ms >= 34U);
                }
            }
        }
    }

    // 9. Parry (high-only metallic) vs Block (low-dominant dull) vs Counter (L->R tacton).
    {
        SpyFeedbackSink sink;
        runtime::FeedbackMixer mixer;
        mixer.SetSink(&sink);
        mixer.Configure(runtime::FeedbackSettings{.master_strength = 100, .screen_shake = 0});

        auto parry = MakeEvent(runtime::FeedbackCueID::ParryBlock, 1.0F);
        parry.status_mask = 0U;
        CHECK(mixer.Trigger(parry, 1000U));
        CHECK(sink.motors[0].low == 0U);
        CHECK(sink.motors[0].high > 0U);

        sink.Clear();
        mixer.Step(1200U);
        auto block = MakeEvent(runtime::FeedbackCueID::ParryBlock, 1.0F);
        block.status_mask = 1U;
        CHECK(mixer.Trigger(block, 1200U));
        CHECK(sink.motors[0].low > sink.motors[0].high);
        CHECK(sink.motors[0].ms >= 34U);

        sink.Clear();
        mixer.Step(1400U);
        auto counter = MakeEvent(runtime::FeedbackCueID::ParryBlock, 1.0F);
        counter.status_mask = 2U;
        CHECK(mixer.Trigger(counter, 1400U));
        CHECK(sink.triggers[0].left > sink.triggers[0].right);
        mixer.Step(1468U);
        CHECK(sink.triggers.back().right > sink.triggers.back().left);
    }
}

#if defined(ENGINE_HAS_SDL)
TEST_CASE("mechanic_catalog and visual_feedback cover all 228 abilities, 18 genes, 26 forms, "
          "and 16 statuses with beams and glimmers")
{
    using PK = platform::gfx::ParticleKind;
    for (std::uint16_t id = 0U; id < runtime::kMechanicAbilityCount; ++id)
    {
        const auto& p = runtime::LookupAbilityVisualProfile(id);
        CHECK(p.ability_id == id);
        const auto response = runtime::ResolveCastResponse(p);
        if (p.luminance == runtime::LuminanceClass::NonLuminous)
        {
            CHECK(response.intensity == 0.0F);
        }
        if (p.family == runtime::MechanicFamily::Placeholder)
        {
            continue;
        }
        using enum runtime::MechanicFamily;
        if (p.family != PhysicalStrike && p.family != HeavySlam && p.family != PrecisionBlade &&
            p.family != TacticalTrick)
        {
            CHECK(response.radiance_gain > 0.0F);
            CHECK(response.radius > 0.0F);
            CHECK(response.mote != PK::LightBeam);
            CHECK(response.mote != PK::LightningBolt);
        }
        CHECK(static_cast<std::uint8_t>(p.primary_kind) < platform::gfx::kParticleKindCount);
        CHECK(static_cast<std::uint8_t>(p.secondary_kind) < platform::gfx::kParticleKindCount);
        CHECK(p.life_sec > 0.0F);
        CHECK(p.alpha_scale >= 0.1F);
    }
    const auto cast = [](std::uint16_t id)
    { return runtime::ResolveCastResponse(runtime::LookupAbilityVisualProfile(id)); };
    // Archive copies share their native shape. The action chooses element and tier.
    CHECK(cast(46).mote == PK::Ember);
    CHECK(cast(47).mote == PK::FrostShard);
    CHECK(cast(91).radius < cast(92).radius);
    CHECK(cast(92).radius < cast(93).radius);
    CHECK(cast(93).radiance_gain == cast(195).radiance_gain);
    CHECK(cast(129).mote == PK::ChrysmSparkle);
    CHECK(cast(130).mote == PK::VenomBubble);
    CHECK(cast(220).mote == cast(221).mote);
    // Non-luminous spells remain strictly non-luminous.
    for (const std::uint16_t non_lum :
         {std::uint16_t{27U}, std::uint16_t{87U}, std::uint16_t{81U}, std::uint16_t{126U},
          std::uint16_t{216U}, std::uint16_t{107U}, std::uint16_t{108U}})
    {
        CHECK(runtime::LookupAbilityVisualProfile(non_lum).luminance ==
              runtime::LuminanceClass::NonLuminous);
    }
    // Heals, revives, wards, and summons layer LightBeam or StarGlimmer accents.
    CHECK(runtime::LookupAbilityVisualProfile(70U).secondary_kind == PK::LightBeam);
    CHECK(runtime::LookupAbilityVisualProfile(76U).secondary_kind == PK::LightBeam);
    CHECK(runtime::LookupAbilityVisualProfile(83U).primary_kind == PK::ShieldHex);
    CHECK(runtime::LookupAbilityVisualProfile(83U).secondary_kind == PK::LightBeam);
    CHECK(runtime::LookupAbilityVisualProfile(99U).secondary_kind == PK::LightBeam);
    CHECK(runtime::LookupAbilityVisualProfile(105U).secondary_kind == PK::LightBeam);
    CHECK(runtime::LookupAbilityVisualProfile(75U).primary_kind == PK::StarGlimmer);

    // Lavaburst (53) must never trigger a screen-smashing impact wave, even when AoE or severe.
    CHECK(!runtime::LookupAbilityVisualProfile(53U).impact_wave);
    {
        platform::gfx::ClearBattleImpactPulses();
        platform::gfx::ClearParticles();
        runtime::FeedbackEvent lava{};
        lava.cue = runtime::FeedbackCueID::SpellImpact;
        lava.category = runtime::FeedbackCategory::Combat;
        lava.spell_id = 53U;
        lava.aoe = 1U;
        lava.style = runtime::kFeedbackFlagSevere;
        lava.screen_x = 160;
        lava.screen_y = 120;
        runtime::DispatchVisualFeedbackEvent(lava, 2, 2, 0);
        platform::gfx::ActiveBattleImpactPulse pulse{};
        CHECK(!platform::gfx::QueryPeakBattleImpactPulse(pulse));
        platform::gfx::ClearParticles();
    }

    for (std::uint8_t g = 0U; g < runtime::kMechanicGeneCount; ++g)
    {
        const auto& gp = runtime::LookupGeneVisualProfile(g);
        CHECK(gp.gene_id == g);
        CHECK(static_cast<std::uint8_t>(gp.kind) < platform::gfx::kParticleKindCount);
    }
    for (std::uint8_t f = 0U; f < static_cast<std::uint8_t>(runtime::kMechanicDragonFormCount); ++f)
    {
        const auto& fp = runtime::LookupDragonFormVisualProfile(f);
        const platform::gfx::PigmentPair canonical = platform::gfx::ResolveDragonFormPigment(f);
        CHECK(fp.form_id == f);
        CHECK(fp.cadence_ticks >= 32U);
        CHECK(fp.start_rgb == canonical.start_rgb);
        CHECK(fp.end_rgb == canonical.end_rgb);
    }
    CHECK(static_cast<std::uint8_t>(runtime::SustainedStatusKind::Count) == 17U);
    for (std::uint8_t s = 0U; s < static_cast<std::uint8_t>(runtime::SustainedStatusKind::Count);
         ++s)
    {
        const auto& sp =
            runtime::LookupSustainedStatusProfile(static_cast<runtime::SustainedStatusKind>(s));
        CHECK(sp.life_sec > 0.0F);
        CHECK(sp.alpha_scale >= 0.1F);
    }

    // Retail power and AoE scaling, plus experimental halo_ribbons/hybrid_plus cascade.
    platform::gfx::ClearWeatherModOverrides();
    platform::gfx::SetWeatherVanillaDisabled(false);
    runtime::FeedbackEvent low_spell{};
    low_spell.cue = runtime::FeedbackCueID::SpellCast;
    low_spell.spell_id = 91U; // Flare
    low_spell.power = 15U;
    low_spell.aoe = false;
    low_spell.screen_x = 180;
    low_spell.screen_y = 120;
    low_spell.origin_x = 100;
    low_spell.origin_y = 120;
    runtime::DispatchVisualFeedbackEvent(low_spell, 2, 0, 0);
    const std::size_t low_count = platform::gfx::ActiveParticleCount();

    platform::gfx::ClearParticles();
    runtime::FeedbackEvent high_spell = low_spell;
    high_spell.power = 120U;
    high_spell.aoe = true;
    runtime::DispatchVisualFeedbackEvent(high_spell, 2, 0, 0);
    const std::size_t high_count = platform::gfx::ActiveParticleCount();
    CHECK(high_count > low_count);

    platform::gfx::ClearParticles();
    runtime::DispatchVisualFeedbackEvent(high_spell, 2, 0, 3);
    CHECK(platform::gfx::ActiveParticleCount() > high_count);
    platform::gfx::ClearParticles();

    // Verify visual feedback fires even when vibration_strength == 0 and screen_shake == 0.
    static std::uint32_t s_last_mask = 0U;
    s_last_mask = 0U;
    SpyFeedbackSink sink;
    runtime::FeedbackSystem feat;
    feat.Bind(&sink, [](std::uint32_t mask) { s_last_mask = mask; }, nullptr, nullptr, nullptr);
    feat.SetAllowed(true);
    feat.Enable();
    runtime::Settings settings{};
    settings.vibration_strength = 0;
    settings.screen_shake = 0;
    settings.combat_particles = 2;
    settings.battle_modern_fx = 2;
    feat.OnSettings(settings);
    const std::uint32_t expected_mask = runtime::kFeedbackMaskCombat | runtime::kFeedbackMaskField |
                                        runtime::kFeedbackMaskMinigame |
                                        runtime::kFeedbackMaskMenuUI;
    CHECK(s_last_mask == expected_mask);

    // Dispatch representative cues across combat, dragon shift, willpower, camp, and minigames.
    platform::gfx::ClearWeatherModOverrides();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::SetRenderImpulsesEnabled(true);
    platform::gfx::SetWeatherVanillaDisabled(false);

    runtime::FeedbackEvent spell{};
    spell.cue = runtime::FeedbackCueID::SpellCast;
    spell.spell_id = 93U; // Inferno
    spell.screen_x = 180;
    spell.screen_y = 120;
    spell.origin_x = 100;
    spell.origin_y = 120;
    // The guest event route must honor spell density independently of physical hit feedback.
    static runtime::FeedbackEvent pending{};
    static bool queued = false;
    feat.Bind(
        &sink, [](std::uint32_t mask) { s_last_mask = mask; },
        [](runtime::FeedbackEvent& out)
        {
            out = pending;
            const bool available = queued;
            queued = false;
            return available;
        },
        nullptr);
    auto particles_for = [&](runtime::FeedbackCueID cue)
    {
        platform::gfx::ClearParticles();
        platform::gfx::ClearRenderLightImpulses();
        pending = spell;
        pending.cue = cue;
        if (cue == runtime::FeedbackCueID::OutgoingCrit)
        {
            pending.spell_id = 0U;
        }
        queued = true;
        feat.OnSettings(settings);
        feat.OnVBlank({});
        return platform::gfx::ActiveParticleCount();
    };
    settings.battle_modern_fx = 0;
    settings.combat_particles = 0;
    settings.spell_particles = 2;
    CHECK(particles_for(runtime::FeedbackCueID::SpellCast) > 0U);
    CHECK((s_last_mask & runtime::kFeedbackMaskCombat) != 0U);
    CHECK(particles_for(runtime::FeedbackCueID::SpellImpact) > 0U);
    CHECK(particles_for(runtime::FeedbackCueID::OutgoingCrit) == 0U);
    feat.SetAllowed(false);
    for (const auto cue :
         {runtime::FeedbackCueID::Heal, runtime::FeedbackCueID::Revive,
          runtime::FeedbackCueID::StatusInflict, runtime::FeedbackCueID::StatusRecover})
    {
        CHECK(particles_for(cue) > 0U);
    }
    settings.spell_particles = 0;
    settings.spell_impact_fx = 2;
    CHECK(particles_for(runtime::FeedbackCueID::SpellCast) == 0U);
    CHECK(particles_for(runtime::FeedbackCueID::SpellImpact) == 1U);
    CHECK(particles_for(runtime::FeedbackCueID::OutgoingCrit) == 1U);
    settings.spell_impact_fx = 0;
    settings.experimental_spell_aura_mode = 2;
    CHECK(particles_for(runtime::FeedbackCueID::SpellImpact) > 0U);
    settings.experimental_spell_aura_mode = 0;
    CHECK(particles_for(runtime::FeedbackCueID::SpellImpact) == 0U);
    feat.SetAllowed(true);
    settings.combat_particles = 2;
    CHECK(particles_for(runtime::FeedbackCueID::OutgoingCrit) > 0U);
    CHECK(particles_for(runtime::FeedbackCueID::SpellImpact) == 0U);
    settings.reduced_motion = true;
    CHECK(particles_for(runtime::FeedbackCueID::OutgoingCrit) == 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    settings.reduced_motion = false;
    settings.spell_particles = 2;
    settings.flash_reduction = true;
    CHECK(particles_for(runtime::FeedbackCueID::SpellCast) == 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    runtime::DispatchVisualFeedbackEvent(spell, 2, 2);
    CHECK(platform::gfx::ActiveParticleCount() > 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() > 0U);

    // Verify StepRenderLightImpulses decays impulse to zero.
    platform::gfx::StepRenderLightImpulses(2.0F);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);

    platform::gfx::ClearParticles();
    for (const auto cue :
         {runtime::FeedbackCueID::LevelUp, runtime::FeedbackCueID::DragonShift,
          runtime::FeedbackCueID::Heartbeat, runtime::FeedbackCueID::CampInn,
          runtime::FeedbackCueID::FishingRecordCatch, runtime::FeedbackCueID::UISave})
    {
        runtime::FeedbackEvent ev{};
        ev.cue = cue;
        ev.screen_x = 160;
        ev.screen_y = 120;
        ev.status_mask = (cue == runtime::FeedbackCueID::Heartbeat) ? 1U : 0U;
        runtime::DispatchVisualFeedbackEvent(ev, 2, 2);
    }
    CHECK(platform::gfx::ActiveParticleCount() >= 10U);

    // Orthogonal toggle test: battle_modern_fx=2 with combat_particles=0 emits zero particles
    // while still firing transient light impulses and battle wave effects.
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::ClearBattleImpactPulses();
    runtime::DispatchVisualFeedbackEvent(spell, 0, 2);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() > 0U);
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::ClearBattleImpactPulses();

    // Field-persistent Poison aura emits subtle motes; healthy field (combatant_count==0) emits 0.
    platform::gfx::ClearParticles();
    FieldEnvironment field_poison{};
    field_poison.region = SceneRoad;
    field_poison.combatant_count = 1U;
    field_poison.combatants[0] = {
        .screen_x = 160,
        .screen_y = 130,
        .status_flags = 1U << 7U,
        .aura_flags = SceneAuraActive,
        .form_or_stat_hint = 0U,
        .surface = {},
        .view_z = 0.0F,
        .slot_id = 1U,
        .body_height_px = 30U,
        .clearance_px = 0U,
        .instance_key = 1U,
    };
    // Sustained field/battle status auras are GPU organic silhouette shaders, not CPU motes.
    platform::gfx::ClearParticles();
    platform::gfx::SeedWeatherParticles(23U);
    runtime::EmitSustainedBattleAuras(field_poison, 2, 0U, 0);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    field_poison.combatant_count = 0U;
    runtime::EmitSustainedBattleAuras(field_poison, 2, 0U, 0);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);

    // Vanilla gate emits zero particles and zero impulses.
    platform::gfx::ClearParticles();
    platform::gfx::SetWeatherVanillaDisabled(true);
    runtime::DispatchVisualFeedbackEvent(spell, 3, 3);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    platform::gfx::SetWeatherVanillaDisabled(false);
    platform::gfx::ClearWeatherModOverrides();

    // Slice F: per-spell anchor roles, crisp duration bounds, unanchored suppression, and AoE
    // wave/cascade deduplication.
    using AR = runtime::SpellAnchorRole;
    CHECK(runtime::LookupAbilityVisualProfile(91U).anchor_role == AR::TargetBurst);
    CHECK(runtime::LookupAbilityVisualProfile(93U).anchor_role == AR::RisingColumn);
    CHECK(runtime::LookupAbilityVisualProfile(96U).anchor_role == AR::FallingBarrage);
    CHECK(runtime::LookupAbilityVisualProfile(97U).life_sec <= 0.17F);
    CHECK(runtime::LookupAbilityVisualProfile(98U).anchor_role == AR::FallingBarrage);
    CHECK(runtime::LookupAbilityVisualProfile(99U).anchor_role == AR::FallingBarrage);
    CHECK(runtime::LookupAbilityVisualProfile(102U).anchor_role == AR::RisingColumn);
    CHECK(runtime::LookupAbilityVisualProfile(102U).gravity >= 0.80F);
    CHECK(runtime::LookupAbilityVisualProfile(105U).anchor_role == AR::RisingColumn);
    CHECK(runtime::LookupAbilityVisualProfile(66U).anchor_role == AR::AreaSweep);
    CHECK(runtime::LookupAbilityVisualProfile(64U).anchor_role == AR::SelfOrigin);
    CHECK(runtime::LookupAbilityVisualProfile(151U).anchor_role == AR::SelfOrigin);
    CHECK(runtime::LookupAbilityVisualProfile(78U).anchor_role == AR::TargetToOriginDrain);
    CHECK(runtime::LookupAbilityVisualProfile(123U).anchor_role == AR::OriginToTarget);
    CHECK(runtime::LookupAbilityVisualProfile(226U).anchor_role == AR::FallingBarrage);
    for (std::uint16_t id = 0U; id < runtime::kMechanicAbilityCount; ++id)
    {
        const auto& p = runtime::LookupAbilityVisualProfile(id);
        if (p.family == runtime::MechanicFamily::Placeholder)
        {
            continue;
        }
        CHECK(p.life_sec <= 0.42F);
        CHECK(p.drag >= 3.0F);
    }
    for (std::uint8_t s = 0U; s < static_cast<std::uint8_t>(runtime::SustainedStatusKind::Count);
         ++s)
    {
        const auto& sp =
            runtime::LookupSustainedStatusProfile(static_cast<runtime::SustainedStatusKind>(s));
        CHECK(sp.life_sec >= 0.35F);
        CHECK(sp.life_sec <= 0.65F);
    }

    // Unanchored SpellCast / SpellImpact / Heal / StatusInflict must be suppressed (no (160, 120)
    // fallback).
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    runtime::FeedbackEvent unanchored_cast{};
    unanchored_cast.cue = runtime::FeedbackCueID::SpellCast;
    unanchored_cast.spell_id = 91U;
    unanchored_cast.screen_x = 180;
    unanchored_cast.screen_y = 120;
    unanchored_cast.origin_x = runtime::kFeedbackCoordUnset;
    unanchored_cast.origin_y = runtime::kFeedbackCoordUnset;
    runtime::DispatchVisualFeedbackEvent(unanchored_cast, 3, 3, 3);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);

    runtime::FeedbackEvent unanchored_impact{};
    unanchored_impact.cue = runtime::FeedbackCueID::SpellImpact;
    unanchored_impact.spell_id = 93U;
    unanchored_impact.screen_x = runtime::kFeedbackCoordUnset;
    unanchored_impact.screen_y = runtime::kFeedbackCoordUnset;
    unanchored_impact.origin_x = 100;
    unanchored_impact.origin_y = 120;
    runtime::DispatchVisualFeedbackEvent(unanchored_impact, 3, 3, 3);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);

    // AoE SpellImpact across multiple targets emits unified impulse once while emitting per-target
    // bursts.
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    runtime::FeedbackEvent aoe_hit{};
    aoe_hit.cue = runtime::FeedbackCueID::SpellImpact;
    aoe_hit.spell_id = 93U; // Inferno
    aoe_hit.aoe = true;
    aoe_hit.combo_step = 1U;
    aoe_hit.origin_x = 80;
    aoe_hit.origin_y = 120;
    aoe_hit.screen_x = 200;
    aoe_hit.screen_y = 110;
    runtime::DispatchVisualFeedbackEvent(aoe_hit, 2, 2, 3);
    const std::size_t after_first_impulses = platform::gfx::ActiveRenderLightImpulseCount();
    const std::size_t after_first_particles = platform::gfx::ActiveParticleCount();
    CHECK(after_first_impulses == 1U);
    aoe_hit.screen_x = 230;
    aoe_hit.screen_y = 135;
    runtime::DispatchVisualFeedbackEvent(aoe_hit, 2, 2, 3);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == after_first_impulses);
    CHECK(platform::gfx::ActiveParticleCount() > after_first_particles);
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
}

TEST_CASE("data_loaders load TOML overrides and fall back cleanly on missing or malformed files")
{
    const std::filesystem::path tmp_root =
        std::filesystem::temp_directory_path() / "bof3_data_loaders_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);

    runtime::ResetEncounterTierOverrides();
    runtime::ResetMechanicCatalogOverrides();

    // Missing directory returns false and leaves defaults untouched.
    CHECK_FALSE(runtime::data::LoadEncounterTierOverrides(tmp_root));
    CHECK_FALSE(runtime::data::LoadMechanicCatalogOverrides(tmp_root));
    CHECK_FALSE(runtime::HasEncounterTierOverrides());

    const auto orig_flare = runtime::LookupAbilityVisualProfile(91U);
    const auto orig_gene0 = runtime::LookupGeneVisualProfile(0U);
    const auto orig_form4 = runtime::LookupDragonFormVisualProfile(4U);
    const auto orig_poison =
        runtime::LookupSustainedStatusProfile(runtime::SustainedStatusKind::Poison);

    std::filesystem::create_directories(tmp_root / "data", ec);

    // Malformed TOML returns false and preserves defaults.
    {
        std::ofstream bad_enc(tmp_root / "data" / "data_encounter_tiers.toml");
        bad_enc << "[[encounters]\nid = not_a_number\n";
        std::ofstream bad_mech(tmp_root / "data" / "data_mechanic_catalog.toml");
        bad_mech << "[[abilities]\nid = ???\n";
    }
    CHECK_FALSE(runtime::data::LoadEncounterTierOverrides(tmp_root));
    CHECK_FALSE(runtime::data::LoadMechanicCatalogOverrides(tmp_root));
    CHECK_FALSE(runtime::HasEncounterTierOverrides());
    CHECK(runtime::LookupAbilityVisualProfile(91U).start_rgb == orig_flare.start_rgb);

    // Valid overrides apply cleanly with precedence over defaults.
    {
        std::ofstream ok_enc(tmp_root / "data" / "data_encounter_tiers.toml");
        ok_enc << "[[encounters]]\nid = 42\ntier = \"super_boss\"\n"
               << "[[enemies]]\nid = 17\ntier = \"mini_boss\"\n";
        std::ofstream ok_mech(tmp_root / "data" / "data_mechanic_catalog.toml");
        ok_mech << "[[abilities]]\nid = 91\nstart_rgb = 0x112233\ntier = 3\nimpact_wave = true\n"
                << "[[genes]]\nid = 0\nstart_rgb = 0x445566\n"
                << "[[dragon_forms]]\nid = 4\ncadence_ticks = 55\n"
                << "[[statuses]]\nstatus = \"poison\"\ncadence_ticks = 44\n";
    }
    CHECK(runtime::data::LoadEncounterTierOverrides(tmp_root));
    CHECK(runtime::data::LoadMechanicCatalogOverrides(tmp_root));
    CHECK(runtime::HasEncounterTierOverrides());

    scaling::EnemyEncounterTier tier{};
    CHECK(runtime::LookupEncounterIdTierOverride(42, tier));
    CHECK(tier == scaling::EnemyEncounterTier::SuperBoss);
    CHECK(runtime::LookupEnemyTypeTierOverride(17U, tier));
    CHECK(tier == scaling::EnemyEncounterTier::MiniBoss);
    CHECK_FALSE(runtime::LookupEncounterIdTierOverride(99, tier));

    CHECK(runtime::LookupAbilityVisualProfile(91U).start_rgb == 0x112233U);
    CHECK(runtime::LookupAbilityVisualProfile(91U).tier == 3U);
    CHECK(runtime::LookupAbilityVisualProfile(91U).impact_wave);
    CHECK(runtime::LookupAbilityVisualProfile(91U).end_rgb == orig_flare.end_rgb);
    CHECK(runtime::LookupGeneVisualProfile(0U).start_rgb == 0x445566U);
    CHECK(runtime::LookupDragonFormVisualProfile(4U).cadence_ticks == 55U);
    CHECK(
        runtime::LookupSustainedStatusProfile(runtime::SustainedStatusKind::Poison).cadence_ticks ==
        44U);

    // Reset restores compiled-in defaults.
    runtime::ResetEncounterTierOverrides();
    runtime::ResetMechanicCatalogOverrides();
    CHECK_FALSE(runtime::HasEncounterTierOverrides());
    CHECK(runtime::LookupAbilityVisualProfile(91U).start_rgb == orig_flare.start_rgb);
    CHECK(runtime::LookupGeneVisualProfile(0U).start_rgb == orig_gene0.start_rgb);
    CHECK(runtime::LookupDragonFormVisualProfile(4U).cadence_ticks == orig_form4.cadence_ticks);
    CHECK(
        runtime::LookupSustainedStatusProfile(runtime::SustainedStatusKind::Poison).cadence_ticks ==
        orig_poison.cadence_ticks);

    std::filesystem::remove_all(tmp_root, ec);
}

TEST_CASE("feedback combat and field bursts carry animated lifetime")
{
    platform::gfx::ClearWeatherModOverrides();
    platform::gfx::SetWeatherVanillaDisabled(false);

    auto check_all_frac = []()
    {
        platform::gfx::StepWeatherParticles(0.05F);
        std::array<platform::gfx::WeatherParticleVertex, 256> verts{};
        const std::size_t n =
            platform::gfx::FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
        CHECK(n >= platform::gfx::kVerticesPerWeatherParticle);
        for (std::size_t i = 0U; i < n; i += platform::gfx::kVerticesPerWeatherParticle)
        {
            const float frac = verts[i].kind - std::floor(verts[i].kind);
            CHECK(frac >= 0.125F);
            CHECK(frac <= 0.375F);
        }
    };

    runtime::FeedbackEvent hit{};
    hit.cue = runtime::FeedbackCueID::OutgoingHit;
    hit.screen_x = 160;
    hit.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(hit, 2, 0, 0);
    check_all_frac();

    platform::gfx::ClearParticles();
    runtime::FeedbackEvent parry{};
    parry.cue = runtime::FeedbackCueID::ParryBlock;
    parry.screen_x = 160;
    parry.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(parry, 2, 0, 0);
    check_all_frac();

    runtime::FeedbackEvent spell{};
    spell.cue = runtime::FeedbackCueID::SpellImpact;
    spell.spell_id = 91U;
    spell.screen_x = 180;
    spell.screen_y = 120;
    spell.origin_x = 100;
    spell.origin_y = 120;
    for (const int aura_mode : {0, 2})
    {
        platform::gfx::ClearParticles();
        runtime::DispatchVisualFeedbackEvent(spell, 2, 0, aura_mode);
        check_all_frac();
    }

    platform::gfx::ClearParticles();
    runtime::FeedbackEvent chest{};
    chest.cue = runtime::FeedbackCueID::ChestOpen;
    chest.screen_x = 160;
    chest.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(chest, 2, 0, 0);
    check_all_frac();

    // SelfOrigin spells (e.g. Weretiger ID 64) anchor both burst and afterglow at origin.
    platform::gfx::ClearParticles();
    runtime::FeedbackEvent self_origin{};
    self_origin.cue = runtime::FeedbackCueID::SpellImpact;
    self_origin.spell_id = 64U;
    self_origin.origin_x = 60;
    self_origin.origin_y = 120;
    self_origin.screen_x = 260;
    self_origin.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(self_origin, 2, 0, 0);
    platform::gfx::StepWeatherParticles(0.05F);
    std::array<platform::gfx::WeatherParticleVertex, 256> self_verts{};
    const std::size_t self_n =
        platform::gfx::FillParticleVertices(self_verts.data(), self_verts.size(), 320.0F, 240.0F);
    CHECK(self_n >= platform::gfx::kVerticesPerWeatherParticle);
    for (std::size_t i = 0U; i < self_n; i += platform::gfx::kVerticesPerWeatherParticle)
    {
        CHECK(self_verts[i].x < 160.0F);
    }

    platform::gfx::ClearParticles();
    platform::gfx::ClearWeatherModOverrides();
}

TEST_CASE("feedback PR 262: elemental weapons, animated motifs, AoE serial, Tiamat, ultrawide")
{
    platform::gfx::ClearWeatherModOverrides();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::SetRenderImpulsesEnabled(true);
    platform::gfx::SetWeatherVanillaDisabled(false);
    platform::gfx::SetActiveVisualViewportWidth(320);

    // Elemental weapon regular hit (Fire) preserves total particle count & single impulse.
    platform::gfx::SyncVisualFxLightControls({.diorama_details = false});
    runtime::FeedbackEvent elem_hit{};
    elem_hit.cue = runtime::FeedbackCueID::OutgoingHit;
    elem_hit.element_mask = 1U << 0U; // Fire
    elem_hit.screen_x = 160;
    elem_hit.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(elem_hit, 2, 0, 0);
    const std::size_t neutral_count = platform::gfx::ActiveParticleCount();
    const std::size_t neutral_impulses = platform::gfx::ActiveRenderLightImpulseCount();

    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::SyncVisualFxLightControls({.diorama_details = true});
    runtime::DispatchVisualFeedbackEvent(elem_hit, 2, 0, 0);
    CHECK(platform::gfx::ActiveParticleCount() == neutral_count);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == neutral_impulses);
    platform::gfx::StepWeatherParticles(0.05F);
    std::array<platform::gfx::WeatherParticleVertex, 256> verts{};
    const std::size_t elem_n =
        platform::gfx::FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
    bool saw_flame_accent = false;
    for (std::size_t i = 0U; i < elem_n; i += platform::gfx::kVerticesPerWeatherParticle)
    {
        if (static_cast<int>(verts[i].kind + 0.5F) ==
            static_cast<int>(platform::gfx::ParticleKind::FlameCinder))
        {
            saw_flame_accent = true;
        }
    }
    CHECK(saw_flame_accent);

    // A real overlay can stay active long after anticipation and before any damage cue.
    FieldEnvironment casting{};
    casting.region = SceneBattle;
    casting.active_bmagic_id = 1U;
    casting.active_actor_x = 240;
    casting.active_actor_y = 90;
    casting.target_actor_x = 80;
    casting.target_actor_y = 140;
    casting.battle_visual_flags = SceneBattleVisActiveActor | SceneBattleVisTargetActor;
    platform::gfx::SyncVisualFxFieldControls({.spell_particles = 2});
    for (const auto ability :
         std::to_array<std::uint16_t>({93, 96, 99, 100, 102, 105, 106, 70, 85, 107, 120, 126, 151}))
    {
        casting.active_ability_id = ability;
        platform::gfx::ClearParticles();
        runtime::EmitSustainedBattleAuras(casting, 0, 0U);
        CHECK(platform::gfx::ActiveParticleCount() == 2U);
    }
    // A sparse present between regular particle ticks still receives the current spell light.
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::ClearParticles();
    casting.active_ability_id = 96;
    runtime::EmitSustainedBattleAuras(casting, 0, 1U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    platform::gfx::StepRenderLightImpulses(0.1F);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    platform::gfx::SetVisualFxFlashReduction(true);
    runtime::EmitSustainedBattleAuras(casting, 0, 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    platform::gfx::SetVisualFxFlashReduction(false);

    // Inferno's column packets own their embers and light, even with no visible target.
    casting.active_ability_id = 93;
    casting.active_bmagic_id = platform::gfx::kInfernoModule;
    runtime::EmitSustainedBattleAuras(casting, 0, 0U);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    const auto foot = platform::gfx::MapScreenToVisualCoord(100.0F, 160.0F);
    platform::gfx::EmitInfernoColumn(foot, 192.0F, 128.0F, 2, 2);
    CHECK(platform::gfx::ActiveParticleCount() == 2U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);
    platform::gfx::ClearRenderLightImpulses();
    casting.active_bmagic_id = 1U;

    casting.active_bmagic_id = platform::gfx::kFirebreathModule;
    for (const auto breath : std::to_array<std::uint16_t>({46, 47}))
    {
        casting.active_ability_id = breath;
        CHECK_FALSE(runtime::BuildActiveSpellTrail(casting, 0U, 2).has_value());
        runtime::EmitSustainedBattleAuras(casting, 0, 0U);
        CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    }
    casting.active_bmagic_id = 1U;
    casting.battle_visual_flags |= SceneBattleVisTargetActor;
    casting.target_actor_x = 78;
    casting.target_actor_y = 140;
    for (const auto kyrie : std::to_array<std::uint16_t>({105, 207}))
    {
        casting.active_ability_id = kyrie;
        const auto shaft = runtime::BuildActiveSpellTrail(casting, 0U, 2);
        const auto glint = runtime::BuildActiveSpellTrail(casting, 4U, 2);
        CHECK(shaft.has_value());
        CHECK(glint.has_value());
        if (!shaft || !glint)
        {
            continue;
        }
        CHECK(shaft->primary.kind == platform::gfx::ParticleKind::LightBeam);
        CHECK(glint->primary.kind == platform::gfx::ParticleKind::SacredSigil);
    }
    // A sweeping breath can point away from the party for most of the cast.
    const auto source =
        platform::gfx::MapScreenToVisualCoord(casting.active_actor_x, casting.active_actor_y);
    for (const auto breath : std::to_array<std::uint16_t>({46, 120, 122, 126}))
    {
        casting.active_ability_id = breath;
        const auto charge = runtime::BuildActiveSpellTrail(casting, 0U, 2);
        CHECK(charge.has_value());
        if (!charge)
        {
            continue;
        }
        CHECK(charge->primary.origin_x == doctest::Approx(source.norm_x));
        CHECK(charge->primary.origin_y == doctest::Approx(source.norm_y));
        CHECK_FALSE(charge->primary.velocity_aligned);
    }
    casting.battle_visual_flags = SceneBattleVisTargetActor;
    CHECK_FALSE(runtime::BuildActiveSpellTrail(casting, 0U, 2).has_value());
    casting.battle_visual_flags |= SceneBattleVisActiveActor;
    platform::gfx::SyncVisualFxFieldControls({});
    platform::gfx::ClearParticles();
    runtime::EmitSustainedBattleAuras(casting, 0, 0U);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);

    // Contact and combat motifs emit animated_lifetime fractional kinds.
    for (const auto cue : {runtime::FeedbackCueID::Miss, runtime::FeedbackCueID::DoorWarp,
                           runtime::FeedbackCueID::Interact, runtime::FeedbackCueID::DragonShift,
                           runtime::FeedbackCueID::DragonRevert, runtime::FeedbackCueID::PartyKO,
                           runtime::FeedbackCueID::EnemyDefeat,
                           runtime::FeedbackCueID::StatusInflict, runtime::FeedbackCueID::Victory,
                           runtime::FeedbackCueID::Preemptive, runtime::FeedbackCueID::LevelUp})
    {
        platform::gfx::ClearParticles();
        runtime::FeedbackEvent ev{};
        ev.cue = cue;
        ev.screen_x = 160;
        ev.screen_y = 120;
        ev.form_genes = 4U; // True Kaiser
        runtime::DispatchVisualFeedbackEvent(ev, 2, 0, 0);
        platform::gfx::StepWeatherParticles(0.05F);
        const std::size_t n =
            platform::gfx::FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
        CHECK(n >= platform::gfx::kVerticesPerWeatherParticle);
        for (std::size_t i = 0U; i < n; i += platform::gfx::kVerticesPerWeatherParticle)
        {
            const float frac = verts[i].kind - std::floor(verts[i].kind);
            CHECK(frac >= 0.124F);
            CHECK(frac <= 0.376F);
        }
    }

    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    runtime::FeedbackEvent contact{};
    contact.cue = runtime::FeedbackCueID::Interact;
    runtime::DispatchVisualFeedbackEvent(contact, 2, 0, 0);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    contact.screen_x = 160;
    contact.screen_y = 120;
    contact.style = static_cast<std::uint8_t>(runtime::FeedbackFlavor::Earth);
    runtime::DispatchVisualFeedbackEvent(contact, 2, 0, 0);
    CHECK(platform::gfx::ActiveParticleCount() > 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);

    // Deterministic AoE serial dedupe: same serial deduplicates, new serial fires again.
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    runtime::FeedbackEvent aoe{};
    aoe.cue = runtime::FeedbackCueID::SpellImpact;
    aoe.spell_id = 93U;
    aoe.aoe = true;
    aoe.combo_step = 1U;
    aoe.origin_x = 80;
    aoe.origin_y = 120;
    aoe.screen_x = 200;
    aoe.screen_y = 110;
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);
    aoe.screen_x = 220;
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);
    aoe.combo_step = 2U;
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 2U);
    // Unserialized (0) scripted/legacy AoE events must never suppress unrelated later events.
    platform::gfx::ClearRenderLightImpulses();
    aoe.combo_step = 0U;
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 2U);

    // Tiamat ID 11 continuous dragon aura ribbons stay NonLuminous (emissive == 0).
    platform::gfx::ClearParticles();
    FieldEnvironment tiamat_env{};
    tiamat_env.region = SceneBattle;
    tiamat_env.combatant_count = 1U;
    tiamat_env.combatants[0] = {
        .screen_x = 160,
        .screen_y = 130,
        .status_flags = 0U,
        .aura_flags = SceneAuraActive | SceneAuraDragonForm,
        .form_or_stat_hint = 11U,
        .surface = {},
        .view_z = 0.0F,
        .slot_id = 1U,
        .body_height_px = 30U,
        .clearance_px = 0U,
        .instance_key = 1U,
    };
    // Sustained dragon/status auras are GPU silhouette shaders and emit zero CPU motes.
    platform::gfx::ClearParticles();
    runtime::EmitSustainedBattleAuras(tiamat_env, 2, 0U, 2);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);

    // Tiamat ID 11 DragonShift keeps emissive == 0 across primary + cascade while keeping impulse.
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    runtime::FeedbackEvent tiamat_shift{};
    tiamat_shift.cue = runtime::FeedbackCueID::DragonShift;
    tiamat_shift.form_genes = 11U;
    tiamat_shift.screen_x = 160;
    tiamat_shift.screen_y = 130;
    runtime::DispatchVisualFeedbackEvent(tiamat_shift, 2, 0, 2);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() >= 1U);
    platform::gfx::StepWeatherParticles(0.05F);
    const std::size_t shift_n =
        platform::gfx::FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
    CHECK(shift_n >= platform::gfx::kVerticesPerWeatherParticle);
    for (std::size_t i = 0U; i < shift_n; i += platform::gfx::kVerticesPerWeatherParticle)
    {
        CHECK(verts[i].emissive == doctest::Approx(0.0F));
    }

    // AP restore item (Heal with status_mask == 2) animates both primary and glimmer lifetimes.
    platform::gfx::ClearParticles();
    runtime::FeedbackEvent ap_item{};
    ap_item.cue = runtime::FeedbackCueID::Heal;
    ap_item.status_mask = 2U;
    ap_item.intensity = 0.85F;
    ap_item.screen_x = 140;
    ap_item.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(ap_item, 2, 0, 0);
    platform::gfx::StepWeatherParticles(0.05F);
    const std::size_t ap_n =
        platform::gfx::FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
    CHECK(ap_n >= platform::gfx::kVerticesPerWeatherParticle);
    for (std::size_t i = 0U; i < ap_n; i += platform::gfx::kVerticesPerWeatherParticle)
    {
        const float frac = verts[i].kind - std::floor(verts[i].kind);
        CHECK(frac >= 0.124F);
        CHECK(frac <= 0.376F);
    }

    // Ultrawide 32:9 exact in-view coordinates (no 34.16px inward clamp) and offscreen culling.
    platform::gfx::ClearParticles();
    platform::gfx::SetActiveVisualViewportWidth(854);
    const auto edge = platform::gfx::MapScreenToVisualCoord(-267.0F, 120.0F);
    CHECK(edge.in_view);
    CHECK(edge.norm_x == doctest::Approx(0.0F).epsilon(0.002F));
    const auto off = platform::gfx::MapScreenToVisualCoord(-500.0F, 120.0F);
    CHECK_FALSE(off.in_view);
    runtime::FeedbackEvent off_hit{};
    off_hit.cue = runtime::FeedbackCueID::OutgoingHit;
    off_hit.screen_x = -500;
    off_hit.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(off_hit, 2, 0, 0);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);

    // An offscreen first receiver cannot consume the shared impulse of a visible AoE hit.
    platform::gfx::ClearRenderLightImpulses();
    aoe.combo_step = 3U;
    aoe.screen_x = -500;
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    aoe.screen_x = -221;
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);
    aoe.screen_x = 320;
    runtime::DispatchVisualFeedbackEvent(aoe, 2, 0, 0);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);

    // Raw status hits use the same pigment and glyph without spawning expanding impact rings.
    platform::gfx::ClearParticles();
    platform::gfx::ClearBattleImpactPulses();
    runtime::FeedbackEvent egg{};
    egg.cue = runtime::FeedbackCueID::StatusInflict;
    egg.status_mask = 1U << 11U;
    egg.screen_x = 160;
    egg.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(egg, 2, 2, 0);
    platform::gfx::ActiveBattleImpactPulse pulse{};
    CHECK_FALSE(platform::gfx::QueryPeakBattleImpactPulse(pulse));
    platform::gfx::StepWeatherParticles(0.05F);
    CHECK(platform::gfx::FillParticleVertices(verts.data(), verts.size(), 854.0F, 240.0F) > 0U);
    CHECK(std::floor(verts[0].kind) ==
          static_cast<float>(
              runtime::LookupSustainedStatusProfile(runtime::SustainedStatusKind::Egg).kind));

    platform::gfx::ClearParticles();
    tiamat_env.combatants[0].screen_x = runtime::kFeedbackCoordUnset;
    runtime::EmitSustainedBattleAuras(tiamat_env, 2, 0U, 2);
    CHECK(platform::gfx::ActiveParticleCount() == 0U);

    // VulnFireDouse vs VulnHolyGloom vs Regen aura signature mapping (zero CPU motes).
    {
        FieldEnvironment fire_env{};
        fire_env.region = SceneBattle;
        fire_env.combatant_count = 1U;
        fire_env.combatants[0] = {
            .screen_x = 160,
            .screen_y = 120,
            .status_flags = 0U,
            .aura_flags = static_cast<uint16_t>(SceneAuraActive | SceneAuraVulnFire),
            .form_or_stat_hint = 0U,
            .surface = {},
            .view_z = 1200.0F,
            .slot_id = 1U,
            .body_height_px = 30U,
            .clearance_px = 0U,
            .instance_key = 1U,
        };
        platform::gfx::ClearParticles();
        runtime::EmitSustainedBattleAuras(fire_env, 2, 0U, 0);
        CHECK(platform::gfx::ActiveParticleCount() == 0U);

        FieldEnvironment both_env = fire_env;
        both_env.combatants[0].aura_flags =
            static_cast<uint16_t>(SceneAuraActive | SceneAuraVulnFire | SceneAuraStatBuff);
        both_env.combatants[0].form_or_stat_hint = 2U;
        const auto sig = platform::gfx::ResolveCombatantAuraSignature(both_env.combatants[0]);
        CHECK(sig.priority > 0);
        const auto holy_sig = platform::gfx::ResolveCombatantAuraSignature(BattleCombatantVisual{
            .screen_x = 160,
            .screen_y = 120,
            .status_flags = 0U,
            .aura_flags = static_cast<uint16_t>(SceneAuraActive | SceneAuraVulnCurse),
            .form_or_stat_hint = 0U,
            .surface = {},
            .view_z = 1200.0F,
            .slot_id = 1U,
            .body_height_px = 30U,
            .clearance_px = 0U,
            .instance_key = 1U,
        });
        CHECK(holy_sig.priority > 0);
        const auto regen_sig = platform::gfx::ResolveCombatantAuraSignature(BattleCombatantVisual{
            .screen_x = 160,
            .screen_y = 120,
            .status_flags = 0U,
            .aura_flags = static_cast<uint16_t>(SceneAuraActive | SceneAuraRegen),
            .form_or_stat_hint = 0U,
            .surface = {},
            .view_z = 1200.0F,
            .slot_id = 1U,
            .body_height_px = 30U,
            .clearance_px = 0U,
            .instance_key = 1U,
        });
        CHECK(regen_sig.active);
        CHECK(regen_sig.shader_kind == doctest::Approx(6.0F));
    }

    platform::gfx::SetActiveVisualViewportWidth(320);
    platform::gfx::SyncVisualFxLightControls({});
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::ClearWeatherModOverrides();
}

TEST_CASE("visual_feedback minimal Okabe-Ito HP/AP/Regen and 3-beat DragonShift motifs")
{
    platform::gfx::ClearWeatherModOverrides();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::ClearBattleImpactPulses();
    platform::gfx::SetRenderImpulsesEnabled(true);
    platform::gfx::SetWeatherVanillaDisabled(false);

    // HP Regen: 4 gentle rising HolyMote particles + soft localized impulse (<= 0.15).
    platform::gfx::ClearParticles();
    runtime::FeedbackEvent regen{};
    regen.cue = runtime::FeedbackCueID::Heal;
    regen.intensity = 0.60F;
    regen.screen_x = 120;
    regen.screen_y = 140;
    runtime::DispatchVisualFeedbackEvent(regen, 2, 2, 0);
    CHECK(platform::gfx::ActiveParticleCount() == 4U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);

    // HP Gain: 6-8 motes + base ImpactRing.
    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    runtime::FeedbackEvent heal{};
    heal.cue = runtime::FeedbackCueID::Heal;
    heal.intensity = 1.0F;
    heal.screen_x = 120;
    heal.screen_y = 140;
    runtime::DispatchVisualFeedbackEvent(heal, 2, 2, 0);
    CHECK(platform::gfx::ActiveParticleCount() >= 7U);
    CHECK(platform::gfx::ActiveParticleCount() <= 9U);

    // AP Regen (intensity 0.60F, status_mask == 2U) must emit ChrysmSparkle AP motif, NOT HP regen.
    platform::gfx::ClearParticles();
    runtime::FeedbackEvent ap_regen{};
    ap_regen.cue = runtime::FeedbackCueID::Heal;
    ap_regen.intensity = 0.60F;
    ap_regen.status_mask = 2U;
    ap_regen.screen_x = 120;
    ap_regen.screen_y = 140;
    runtime::DispatchVisualFeedbackEvent(ap_regen, 2, 2, 0);
    platform::gfx::StepWeatherParticles(0.05F);
    std::array<platform::gfx::WeatherParticleVertex, 256> verts{};
    const std::size_t ap_n =
        platform::gfx::FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
    CHECK(ap_n >= platform::gfx::kVerticesPerWeatherParticle);
    CHECK(static_cast<int>(std::floor(verts[0].kind)) ==
          static_cast<int>(platform::gfx::ParticleKind::ChrysmSparkle));

    // AP Drain (PoisonTick, status_mask == 2U): 3-4 VoidWisp descending wisps.
    platform::gfx::ClearParticles();
    runtime::FeedbackEvent ap_drain{};
    ap_drain.cue = runtime::FeedbackCueID::PoisonTick;
    ap_drain.status_mask = 2U;
    ap_drain.screen_x = 120;
    ap_drain.screen_y = 140;
    runtime::DispatchVisualFeedbackEvent(ap_drain, 2, 2, 0);
    CHECK(platform::gfx::ActiveParticleCount() >= 3U);
    CHECK(platform::gfx::ActiveParticleCount() <= 4U);

    // DragonShift 3-beat choreography keeps wave bounded (<= 0.50F WCAG flash safety).
    platform::gfx::ClearParticles();
    platform::gfx::ClearBattleImpactPulses();
    runtime::FeedbackEvent shift{};
    shift.cue = runtime::FeedbackCueID::DragonShift;
    shift.form_genes = 4U; // True Kaiser
    shift.screen_x = 160;
    shift.screen_y = 120;
    runtime::DispatchVisualFeedbackEvent(shift, 2, 2, 0);
    platform::gfx::ActiveBattleImpactPulse pulse{};
    CHECK(platform::gfx::QueryPeakBattleImpactPulse(pulse));
    CHECK(pulse.intensity <= 0.50F + 0.0001F);

    platform::gfx::ClearParticles();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::ClearBattleImpactPulses();
    platform::gfx::ClearWeatherModOverrides();
}
#endif

TEST_CASE("feedback: ERM low motor >= 34ms invariant, standalone audio ducking, and Perlin shake")
{
    // Every built-in cue step must satisfy low == 0 or ms >= 34 to avoid ERM stiction.
    for (std::size_t i = 0U; i < runtime::FeedbackMixer::kCueCount; ++i)
    {
        const auto pattern = runtime::GetFeedbackPattern(static_cast<runtime::FeedbackCueID>(i));
        for (const auto& step : pattern.steps)
        {
            CHECK((step.low <= 0.0F || step.ms >= 34U));
        }
    }

    // Standalone audio_ducking + rumble: OutgoingCrit stepped across partial step boundaries never
    // dispatches < 34ms nonzero low motor pulses and preserves smooth ducking through expiry.
    SpyFeedbackSink sink;
    runtime::FeedbackMixer mixer;
    mixer.SetSink(&sink);
    mixer.Configure(runtime::FeedbackSettings{
        .master_strength = 100,
        .screen_shake = 0,
        .combat = true,
        .audio_ducking = true,
    });
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::OutgoingCrit), 1000U));
    for (const std::uint64_t t : {1030U, 1060U, 1100U, 1120U, 1130U, 1140U})
    {
        mixer.Step(t);
        CHECK(sink.last_duck_gain == doctest::Approx(mixer.ActiveDuckGain()));
    }
    for (const auto& m : sink.motors)
    {
        if (m.low > 0U)
        {
            CHECK(m.ms >= 34U);
        }
    }
    CHECK(mixer.ActiveDuckGain() < 0.90F);
    CHECK(sink.last_duck_gain < 0.90F);
    // After impact finishes, release smoothly returns toward 1.0.
    mixer.Step(1500U);
    mixer.Step(2200U);
    CHECK(mixer.ActiveDuckGain() >= 0.95F);

    // Perlin trauma^2 shake is continuous across 15ms -> 16ms boundary (no discontinuous white
    // jump).
    sink.Clear();
    mixer.StopAll();
    mixer.Configure(runtime::FeedbackSettings{
        .master_strength = 0,
        .screen_shake = 100,
        .combat = true,
        .audio_ducking = false,
    });
    CHECK(mixer.Trigger(MakeEvent(runtime::FeedbackCueID::BossRoar), 5000U));
    mixer.Step(5015U);
    const auto s15 = sink.last_shake;
    mixer.Step(5016U);
    const auto s16 = sink.last_shake;
    CHECK(std::fabs(s16.first - s15.first) < 0.35F);
    CHECK(std::fabs(s16.second - s15.second) < 0.35F);
}
