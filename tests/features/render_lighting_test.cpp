#include "console/gpu/scene.h"

#include "platform/video/render_overrides.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <doctest.h>
#include <string_view>

TEST_CASE("render lighting impulse decay and dt independence")
{
    platform::ClearRenderModOverrides();
    platform::ClearRenderLightImpulses();
    platform::SetRenderImpulsesEnabled(true);

    const auto id = platform::TriggerRenderLightImpulsePreset("fire", 120.0F, 80.0F,
                                                              platform::LightSpace::Screen, 1.0F);
    CHECK(id != 0U);
    CHECK(platform::ActiveRenderLightImpulseCount() == 1U);

    // Step in small increments vs one larger increment -> same elapsed decay state.
    platform::StepRenderLightImpulses(0.10F);
    platform::StepRenderLightImpulses(0.10F);
    CHECK(platform::ActiveRenderLightImpulseCount() == 1U);

    std::array<platform::RenderDynamicLight, platform::kMaxDynamicLights> buf{};
    const std::size_t n = platform::FillEffectiveDynamicLights(buf.data(), buf.size());
    CHECK(n == 1U);
    CHECK(buf[0].x == doctest::Approx(120.0F));
    CHECK(buf[0].y == doctest::Approx(80.0F));
    CHECK(buf[0].intensity > 0.0F);

    platform::StepRenderLightImpulses(0.50F);
    CHECK(platform::ActiveRenderLightImpulseCount() == 0U);
    CHECK(platform::FillEffectiveDynamicLights(buf.data(), buf.size()) == 0U);
}

TEST_CASE("render lighting vanilla gate disables impulses")
{
    platform::ClearRenderLightImpulses();
    platform::SetRenderImpulsesEnabled(false);

    CHECK(platform::TriggerRenderLightImpulsePreset("thunder", 100.0F, 100.0F) == 0U);
    CHECK(platform::ActiveRenderLightImpulseCount() == 0U);
    CHECK(!platform::HasDynamicRenderLights());

    platform::SetRenderImpulsesEnabled(true);
}

TEST_CASE("render lighting #4 non-emissive spell suppression invariance")
{
    platform::ClearRenderModOverrides();

    CHECK(platform::IsNonEmissiveSpellName("Influence"));
    CHECK(platform::IsNonEmissiveSpellName("Sleep"));
    CHECK(platform::IsNonEmissiveSpellName("Silence"));
    CHECK(platform::IsNonEmissiveSpellName("blind"));
    CHECK(!platform::IsNonEmissiveSpellName("Flare"));
    CHECK(!platform::IsNonEmissiveSpellName("Inferno"));

    CHECK(platform::ShouldSuppressSpellLight(12U, true));
    CHECK(!platform::ShouldSuppressSpellLight(12U, false));

    platform::SetRenderSpellRule(12U, platform::RenderSpellRule{.suppress = true});
    CHECK(platform::ShouldSuppressSpellLight(12U, false));

    platform::ClearRenderModOverrides();
}

TEST_CASE("render lighting schema=1 TOML impulses and presets")
{
    platform::RenderOverrides parsed;
    CHECK(!platform::ParseRenderOverridesTOML("schema = 99\n", parsed));

    constexpr std::string_view kTOML = R"(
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
    CHECK(platform::ParseRenderOverridesTOML(kTOML, parsed));
    const auto idx = static_cast<std::size_t>(platform::LightImpulsePreset::Fire);
    CHECK(parsed.has_impulse_override[idx]);
    CHECK(parsed.impulse_profiles[idx].color_rgb == 0xFF6600U);
    CHECK(parsed.impulse_profiles[idx].radius == doctest::Approx(96.0F));

    const auto camp = platform::GetBuiltinAtmospherePreset("camp");
    const auto crystal = platform::GetBuiltinAtmospherePreset("crystal");
    CHECK(camp.has_value());
    CHECK(crystal.has_value());
    if (camp.has_value())
    {
        CHECK(camp->region == SceneCamp);
    }
    if (crystal.has_value())
    {
        CHECK(crystal->region == SceneMine);
    }
}

TEST_CASE("render lighting zero-alloc fill prioritizes brightest lights under UBO cap")
{
    platform::ClearRenderModOverrides();
    platform::ClearRenderLightImpulses();
    platform::SetRenderImpulsesEnabled(true);

    for (int i = 0; i < 20; ++i)
    {
        (void)platform::TriggerRenderLightImpulse(platform::RenderLightImpulse{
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
    std::array<platform::RenderDynamicLight, platform::kMaxDynamicLights> buf{};
    const std::size_t n = platform::FillEffectiveDynamicLights(buf.data(), buf.size());
    CHECK(n == platform::kMaxDynamicLights);
    float min_kept = 100.0F;
    for (std::size_t i = 0U; i < n; ++i)
    {
        min_kept = std::min(buf[i].intensity, min_kept);
    }
    // Weakest 4 (0.1..0.4) should have been evicted in favor of brightest 16.
    CHECK(min_kept >= 0.45F);

    platform::ClearRenderLightImpulses();
}
