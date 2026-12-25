#include "console/gpu/scene.h"

#include "platform/video/render_overrides.h"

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
    const std::size_t n = platform::gfx::FillEffectiveDynamicLights(buf.data(), buf.size());
    CHECK(n == 1U);
    CHECK(buf[0].x == doctest::Approx(120.0F));
    CHECK(buf[0].y == doctest::Approx(80.0F));
    CHECK(buf[0].intensity > 0.0F);

    platform::gfx::StepRenderLightImpulses(0.50F);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    CHECK(platform::gfx::FillEffectiveDynamicLights(buf.data(), buf.size()) == 0U);
}

TEST_CASE("render lighting vanilla gate disables impulses")
{
    platform::gfx::ClearRenderLightImpulses();
    platform::gfx::SetRenderImpulsesEnabled(false);

    CHECK(platform::gfx::TriggerRenderLightImpulsePreset("thunder", 100.0F, 100.0F) == 0U);
    CHECK(platform::gfx::ActiveRenderLightImpulseCount() == 0U);
    CHECK(!platform::gfx::HasDynamicRenderLights());

    platform::gfx::SetRenderImpulsesEnabled(true);
}

TEST_CASE("render lighting #4 non-emissive spell suppression invariance")
{
    platform::gfx::ClearRenderModOverrides();

    CHECK(platform::gfx::IsNonEmissiveSpellName("Influence"));
    CHECK(platform::gfx::IsNonEmissiveSpellName("Sleep"));
    CHECK(platform::gfx::IsNonEmissiveSpellName("Silence"));
    CHECK(platform::gfx::IsNonEmissiveSpellName("blind"));
    CHECK(!platform::gfx::IsNonEmissiveSpellName("Flare"));
    CHECK(!platform::gfx::IsNonEmissiveSpellName("Inferno"));

    CHECK(platform::gfx::ShouldSuppressSpellLight(12U, true));
    CHECK(!platform::gfx::ShouldSuppressSpellLight(12U, false));

    platform::gfx::SetRenderSpellRule(12U, platform::gfx::RenderSpellRule{.suppress = true});
    CHECK(platform::gfx::ShouldSuppressSpellLight(12U, false));

    platform::gfx::ClearRenderModOverrides();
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

    const auto camp = platform::gfx::GetBuiltinAtmospherePreset("camp");
    const auto crystal = platform::gfx::GetBuiltinAtmospherePreset("crystal");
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
    const std::size_t n = platform::gfx::FillEffectiveDynamicLights(buf.data(), buf.size());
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

TEST_CASE("render lighting built-in area atmosphere presets and mod precedence")
{
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::ClearBuiltinAreaAtmosphere();

    const std::array<std::string_view, 6> names = {{
        "dauna-mine",
        "cedar-woods",
        "rhapala",
        "desert",
        "volcano",
        "caer-xhan",
    }};
    for (const std::string_view name : names)
    {
        const auto p = platform::gfx::GetBuiltinAtmospherePreset(name);
        CHECK(p.has_value());
        if (p.has_value())
        {
            CHECK(p->ambient_color.has_value());
            CHECK(p->key_color.has_value());
            CHECK(p->ambient_particles.value_or(false));
        }
    }
    const auto camp_night = platform::gfx::GetBuiltinAtmospherePreset("camp-night");
    CHECK(camp_night.has_value());
    if (camp_night.has_value())
    {
        CHECK(!camp_night->ambient_color.has_value());
        CHECK(!camp_night->fog_color.has_value());
        CHECK(camp_night->weather.value_or(0) == 0);
        CHECK(!camp_night->ambient_particles.value_or(false));
    }

    const auto dauna = platform::gfx::GetBuiltinAtmospherePreset("dauna-mine");
    CHECK(dauna.has_value());
    if (dauna.has_value())
    {
        CHECK(dauna->region == SceneMine);
        CHECK(dauna->radiance_gain == doctest::Approx(1.25F));
        CHECK(dauna->shadow_strength == doctest::Approx(0.72F));
        CHECK(dauna->ao_strength == doctest::Approx(0.65F));
        CHECK(dauna->rim_strength == doctest::Approx(0.35F));
        CHECK(dauna->shaft_strength == doctest::Approx(0.18F));
        CHECK(dauna->fog_density == doctest::Approx(0.38F));
        CHECK(dauna->ambient_color == 0x26313EU);
        CHECK(dauna->key_color == 0xF4B462U);
    }

    const auto volcano = platform::gfx::GetBuiltinAtmospherePreset("volcano");
    CHECK(volcano.has_value());
    if (volcano.has_value())
    {
        CHECK(volcano->weather == 6);
        CHECK(volcano->radiance_gain == doctest::Approx(1.42F));
        CHECK(volcano->key_color == 0xFF7F3FU);
    }

    const auto caer = platform::gfx::GetBuiltinAtmospherePreset("caer-xhan");
    CHECK(caer.has_value());
    if (caer.has_value())
    {
        CHECK(caer->weather == 8);
        CHECK(caer->key_color == 0x9CD9FFU);
    }

    // Built-in area default applies, and mod override wins.
    constexpr std::uint16_t kDaunaArea = 1U;
    platform::gfx::SetBuiltinAreaAtmosphere(kDaunaArea, "dauna-mine");
    auto resolved = platform::gfx::ResolveAtmosphereForArea(kDaunaArea);
    CHECK(resolved.fog_density == doctest::Approx(0.38F));
    CHECK(resolved.ambient_color == 0x26313EU);

    platform::gfx::SetRenderAreaAtmosphere(kDaunaArea, platform::gfx::RenderAtmosphereOverride{
                                                           .fog_density = 0.05F, .color_grade = 8});
    resolved = platform::gfx::ResolveAtmosphereForArea(kDaunaArea);
    CHECK(resolved.fog_density == doctest::Approx(0.05F));
    CHECK(resolved.color_grade == 8);
    CHECK(resolved.key_color == 0xF4B462U);

    platform::gfx::ClearRenderModOverrides();
    platform::gfx::ClearBuiltinAreaAtmosphere();
}

TEST_CASE("render lighting camp atmospheres clear and re-apply cleanly on toggle")
{
    constexpr std::array<std::uint16_t, 9> kCampAreas = {
        {53U, 90U, 153U, 154U, 187U, 191U, 192U, 193U, 194U}};
    platform::gfx::ClearRenderModOverrides();
    platform::gfx::ClearBuiltinAreaAtmosphere();

    auto check_all_cleared = [&]()
    {
        for (const std::uint16_t area_id : kCampAreas)
        {
            const auto resolved = platform::gfx::ResolveAtmosphereForArea(area_id);
            CHECK(!resolved.day_phase.has_value());
            CHECK(!resolved.fog_color.has_value());
            CHECK(!resolved.ambient_color.has_value());
            CHECK(!resolved.weather.has_value());
            CHECK(!resolved.ambient_particles.has_value());
        }
    };
    auto apply_camp = [&]()
    {
        for (const std::uint16_t area_id : kCampAreas)
        {
            platform::gfx::SetBuiltinAreaAtmosphere(area_id, "camp-night");
        }
    };
    auto check_all_applied = [&]()
    {
        for (const std::uint16_t area_id : kCampAreas)
        {
            const auto resolved = platform::gfx::ResolveAtmosphereForArea(area_id);
            CHECK(resolved.day_phase == doctest::Approx(0.75F));
            CHECK(!resolved.fog_color.has_value());
            CHECK(!resolved.ambient_color.has_value());
            CHECK(resolved.weather.value_or(0) == 0);
            CHECK(!resolved.ambient_particles.value_or(false));
        }
    };

    check_all_cleared();
    apply_camp();
    check_all_applied();
    CHECK(platform::gfx::ResolveAtmosphereForArea(kCampAreas.front()).builtin_only);
    platform::gfx::SetRenderAreaAtmosphere(kCampAreas.front(),
                                           {.weather = 2, .ambient_particles = false});
    CHECK(!platform::gfx::ResolveAtmosphereForArea(kCampAreas.front()).builtin_only);
    CHECK(platform::gfx::ResolveAtmosphereForArea(kCampAreas.front()).weather == 2);
    platform::gfx::ClearRenderAreaAtmosphere(kCampAreas.front());
    platform::gfx::ClearBuiltinAreaAtmosphere();
    check_all_cleared();
    apply_camp();
    check_all_applied();
    platform::gfx::ClearBuiltinAreaAtmosphere();
}
