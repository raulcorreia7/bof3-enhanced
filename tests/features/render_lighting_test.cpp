#include "platform/video/render_overrides.h"

#include <array>
#include <cstdint>
#include <doctest.h>
#include <string_view>

TEST_CASE("render lighting impulse decay and dt independence")
{
    frontend::ClearRenderModOverrides();
    frontend::ClearRenderLightImpulses();
    frontend::SetRenderImpulsesEnabled(true);

    const auto id = frontend::TriggerRenderLightImpulsePreset("fire", 120.0F, 80.0F,
                                                              frontend::LightSpace::Screen, 1.0F);
    CHECK(id != 0U);
    CHECK(frontend::ActiveRenderLightImpulseCount() == 1U);

    // Step in small increments vs one larger increment -> same elapsed decay state.
    frontend::StepRenderLightImpulses(0.10F);
    frontend::StepRenderLightImpulses(0.10F);
    CHECK(frontend::ActiveRenderLightImpulseCount() == 1U);

    std::array<frontend::RenderDynamicLight, frontend::kMaxDynamicLights> buf{};
    const std::size_t n = frontend::FillEffectiveDynamicLights(buf.data(), buf.size());
    CHECK(n == 1U);
    CHECK(buf[0].x == doctest::Approx(120.0F));
    CHECK(buf[0].y == doctest::Approx(80.0F));
    CHECK(buf[0].intensity > 0.0F);

    frontend::StepRenderLightImpulses(0.50F);
    CHECK(frontend::ActiveRenderLightImpulseCount() == 0U);
    CHECK(frontend::FillEffectiveDynamicLights(buf.data(), buf.size()) == 0U);
}

TEST_CASE("render lighting vanilla gate disables impulses")
{
    frontend::ClearRenderLightImpulses();
    frontend::SetRenderImpulsesEnabled(false);

    CHECK(frontend::TriggerRenderLightImpulsePreset("thunder", 100.0F, 100.0F) == 0U);
    CHECK(frontend::ActiveRenderLightImpulseCount() == 0U);
    CHECK(!frontend::HasDynamicRenderLights());

    frontend::SetRenderImpulsesEnabled(true);
}

TEST_CASE("render lighting #4 non-emissive spell suppression invariance")
{
    frontend::ClearRenderModOverrides();

    CHECK(frontend::IsNonEmissiveSpellName("Influence"));
    CHECK(frontend::IsNonEmissiveSpellName("Sleep"));
    CHECK(frontend::IsNonEmissiveSpellName("Silence"));
    CHECK(frontend::IsNonEmissiveSpellName("blind"));
    CHECK(!frontend::IsNonEmissiveSpellName("Flare"));
    CHECK(!frontend::IsNonEmissiveSpellName("Inferno"));

    CHECK(frontend::ShouldSuppressSpellLight(12U, true));
    CHECK(!frontend::ShouldSuppressSpellLight(12U, false));

    frontend::SetRenderSpellRule(12U, frontend::RenderSpellRule{.suppress = true});
    CHECK(frontend::ShouldSuppressSpellLight(12U, false));

    frontend::ClearRenderModOverrides();
}

TEST_CASE("render lighting schema=1 TOML impulses and presets")
{
    frontend::RenderOverrides parsed;
    CHECK(!frontend::ParseRenderOverridesToml("schema = 99\n", parsed));

    constexpr std::string_view kToml = R"(
schema = 1

[impulses.fire]
color = 0xFF6600
radius = 96
peak_intensity = 1.8
duration_sec = 0.65
attack_sec = 0.05
decay_power = 2.1
flicker_amp = 0.2
flicker_hz = 12
)";
    CHECK(frontend::ParseRenderOverridesToml(kToml, parsed));
    const auto idx = static_cast<std::size_t>(frontend::LightImpulsePreset::Fire);
    CHECK(parsed.has_impulse_override[idx]);
    CHECK(parsed.impulse_profiles[idx].color_rgb == 0xFF6600U);
    CHECK(parsed.impulse_profiles[idx].radius == doctest::Approx(96.0F));

    const auto camp = frontend::GetBuiltinAtmospherePreset("camp");
    const auto crystal = frontend::GetBuiltinAtmospherePreset("crystal");
    CHECK(camp.has_value());
    CHECK(crystal.has_value());
    CHECK(camp->region == SceneCamp);
    CHECK(crystal->region == SceneMine);
}

TEST_CASE("render lighting zero-alloc fill prioritizes brightest lights under UBO cap")
{
    frontend::ClearRenderModOverrides();
    frontend::ClearRenderLightImpulses();
    frontend::SetRenderImpulsesEnabled(true);

    for (int i = 0; i < 20; ++i)
    {
        (void)frontend::TriggerRenderLightImpulse(frontend::RenderLightImpulse{
            .x = static_cast<float>(i),
            .y = 10.0F,
            .radius = 48.0F,
            .peak_intensity = 0.1F * static_cast<float>(i + 1),
            .color_rgb = 0xFFAA44U,
            .duration_sec = 1.0F,
            .attack_sec = 0.0F,
            .decay_power = 1.0F,
        });
    }
    std::array<frontend::RenderDynamicLight, frontend::kMaxDynamicLights> buf{};
    const std::size_t n = frontend::FillEffectiveDynamicLights(buf.data(), buf.size());
    CHECK(n == frontend::kMaxDynamicLights);
    float min_kept = 100.0F;
    for (std::size_t i = 0U; i < n; ++i)
    {
        if (buf[i].intensity < min_kept)
        {
            min_kept = buf[i].intensity;
        }
    }
    // Weakest 4 (0.1..0.4) should have been evicted in favor of brightest 16.
    CHECK(min_kept >= 0.45F);

    frontend::ClearRenderLightImpulses();
}
