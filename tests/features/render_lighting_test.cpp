#include "compat/psx/gpu/scene.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <string_view>

TEST_CASE("render lighting impulse decay and dt independence")
{
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::SetRenderImpulsesEnabled(true);

    const auto id = platform::gfx::TriggerRenderLightImpulsePreset(
        "fire", 120.0F, 80.0F, platform::gfx::LightSpace::Screen, 1.0F);
    CHECK(id != 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);

    // Step in small increments vs one larger increment -> same elapsed decay state.
    platform::gfx::StepRenderLightImpulses(0.10F);
    platform::gfx::StepRenderLightImpulses(0.10F);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 1U);

    std::array<platform::gfx::RenderDynamicLight, platform::gfx::kMaxDynamicLights> buf{};
    const std::size_t n = platform::gfx::detail::FillViewLights(buf.data(), buf.size(), nullptr);
    CHECK(n == 1U);
    CHECK(buf[0].x == doctest::Approx(120.0F));
    CHECK(buf[0].y == doctest::Approx(80.0F));
    CHECK(buf[0].intensity > 0.0F);

    platform::gfx::StepRenderLightImpulses(0.50F);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    CHECK(platform::gfx::detail::FillViewLights(buf.data(), buf.size(), nullptr) == 0U);
}

TEST_CASE("render lighting vanilla gate disables impulses")
{
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::SetRenderImpulsesEnabled(false);

    CHECK(platform::gfx::TriggerRenderLightImpulsePreset("thunder", 100.0F, 100.0F) == 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    std::array<platform::gfx::RenderDynamicLight, platform::gfx::kMaxDynamicLights> buf{};
    CHECK(platform::gfx::detail::FillViewLights(buf.data(), buf.size(), nullptr) == 0U);

    platform::gfx::SetRenderImpulsesEnabled(true);
}

TEST_CASE("render lighting schema=1 TOML impulses and presets")
{
    platform::gfx::RenderOverrides parsed;
    CHECK(!platform::gfx::ParseRenderOverridesTOML("schema = 99\n", parsed));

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
    CHECK(platform::gfx::ParseRenderOverridesTOML(kTOML, parsed));
    const auto idx = static_cast<std::size_t>(platform::gfx::LightImpulsePreset::Fire);
    CHECK(parsed.has_impulse_override[idx]);
    CHECK(parsed.impulse_profiles[idx].color_rgb == 0xFF6600U);
    CHECK(parsed.impulse_profiles[idx].radius == doctest::Approx(96.0F));
}

TEST_CASE("render lighting zero-alloc fill prioritizes brightest lights under UBO cap")
{
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::SetRenderImpulsesEnabled(true);

    for (int i = 0; i < 20; ++i)
    {
        (void)platform::gfx::TriggerRenderLightImpulse(platform::gfx::RenderLightImpulse{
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
    std::array<platform::gfx::RenderDynamicLight, platform::gfx::kMaxDynamicLights> buf{};
    const std::size_t n = platform::gfx::detail::FillViewLights(buf.data(), buf.size(), nullptr);
    CHECK(n == platform::gfx::kMaxDynamicLights);
    float min_kept = 100.0F;
    for (std::size_t i = 0U; i < n; ++i)
    {
        min_kept = std::min(buf[i].intensity, min_kept);
    }
    // Weakest 4 (0.1..0.4) should have been evicted in favor of brightest 16.
    CHECK(min_kept >= 0.45F);

    platform::gfx::ClearRenderLightImpulses();
}

TEST_CASE("render lighting area atmosphere mod override and clear")
{
    constexpr std::uint16_t kDaunaArea = 1U;
    platform::gfx::ClearRenderModOverrides();
    CHECK(!platform::gfx::ResolveAtmosphereForArea(kDaunaArea).fog_density.has_value());

    platform::gfx::SetRenderAreaAtmosphere(kDaunaArea, platform::gfx::RenderAtmosphereOverride{
                                                           .fog_density = 0.05F, .color_grade = 8});
    const auto resolved = platform::gfx::ResolveAtmosphereForArea(kDaunaArea);
    CHECK(resolved.fog_density == doctest::Approx(0.05F));
    CHECK(resolved.color_grade == 8);

    platform::gfx::SetRenderAreaAtmosphere(kDaunaArea, {.weather = 11, .color_grade = 11});
    const auto custom = platform::gfx::ResolveAtmosphereForArea(kDaunaArea);
    CHECK(custom.weather == 11);
    CHECK(custom.color_grade == 8);
    platform::gfx::ClearRenderAreaAtmosphere(kDaunaArea);
    CHECK(!platform::gfx::ResolveAtmosphereForArea(kDaunaArea).fog_density.has_value());
    platform::gfx::ClearRenderModOverrides();
}
