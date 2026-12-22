#include "platform/video/weather_particles.h"

#include <array>
#include <cstddef>
#include <doctest.h>
#include <string_view>

namespace
{
using namespace platform;

TEST_CASE("weather_particles: presets and kinds round-trip cleanly")
{
    constexpr std::array<std::string_view, 11> kPresets = {
        "clear",     "rain",   "storm",     "snow",   "blizzard", "dust",
        "fireflies", "embers", "sandstorm", "chrysm", "leaves",
    };
    for (const std::string_view name : kPresets)
    {
        const auto parsed = FindWeatherPreset(name);
        CHECK(parsed.has_value());
        if (parsed.has_value())
        {
            CHECK(WeatherPresetName(*parsed) == name);
        }
    }
    CHECK(!FindWeatherPreset("nonexistent_weather").has_value());

    constexpr std::array<std::string_view, 8> kKinds = {
        "rain",  "rain_splash", "snow",           "firefly",
        "ember", "desert_sand", "chrysm_sparkle", "leaf_petal",
    };
    for (const std::string_view name : kKinds)
    {
        const auto parsed = FindParticleKind(name);
        CHECK(parsed.has_value());
        if (parsed.has_value())
        {
            CHECK(ParticleKindName(*parsed) == name);
        }
    }
    CHECK(!FindParticleKind("nonexistent_kind").has_value());
}

TEST_CASE("weather_particles: schema=1 TOML parsing and area overrides")
{
    ClearWeatherModOverrides();
    SetWeatherVanillaDisabled(false);

    WeatherPresetTable table{};
    const bool ok = ParseWeatherPresetsTOML(R"(
schema = 1

[weather]
preset = "rain"
intensity = 1.25
wind_x = -0.35
wind_y = 0.85
tint_rgb = 0x80B0FF
light_gain = 1.5
enabled = true

[area.42]
preset = "embers"
intensity = 0.9
light_gain = 2.0
)",
                                            table);
    CHECK(ok);
    if (!ok)
    {
        return;
    }
    CHECK(table.schema == 1U);
    CHECK(table.global.preset == WeatherPreset::Rain);
    CHECK(table.global.intensity == doctest::Approx(1.25F));
    CHECK(table.global.wind_x == doctest::Approx(-0.35F));
    CHECK(table.global.tint_rgb == 0x80B0FFU);
    CHECK(table.area_overrides[42].has_value());
    if (table.area_overrides[42].has_value())
    {
        CHECK(table.area_overrides[42]->preset == WeatherPreset::Embers);
        CHECK(table.area_overrides[42]->light_gain == doctest::Approx(2.0F));
    }

    SetPackWeatherTable(table);
    CHECK(GetEffectiveWeather(0U).preset == WeatherPreset::Rain);
    CHECK(GetEffectiveWeather(42U).preset == WeatherPreset::Embers);

    SetAreaWeatherOverride(42U, MakeDefaultWeatherConfig(WeatherPreset::Snow, 0.6F));
    CHECK(GetEffectiveWeather(42U).preset == WeatherPreset::Snow);
    ClearAreaWeatherOverride(42U);
    CHECK(GetEffectiveWeather(42U).preset == WeatherPreset::Embers);

    // Reject unsupported schema version.
    WeatherPresetTable bad{};
    CHECK(!ParseWeatherPresetsTOML("schema = 99\n[weather]\npreset = \"rain\"\n", bad));

    ClearWeatherModOverrides();
}

TEST_CASE("weather_particles: fixed SOA pool cap, swap-remove, depth sort, and RC lights")
{
    ClearWeatherModOverrides();
    SetWeatherVanillaDisabled(false);
    SeedWeatherParticles(1337U);

    // Emit more than pool capacity to verify hard cap with zero overflow.
    const std::size_t emitted = EmitParticles({
        .kind = ParticleKind::Ember,
        .layer = ParticleLayer::Effect,
        .count = kMaxWeatherParticles + 128U,
        .origin_x = 0.5F,
        .origin_y = 0.5F,
        .life_sec = 0.5F,
        .emissive = 1.0F,
        .color_rgb = 0xFF7020U,
    });
    CHECK(emitted == kMaxWeatherParticles);
    CHECK(ActiveParticleCount() == kMaxWeatherParticles);

    // Advance a frame so fade-in begins, then verify RC light extraction is capped at 8.
    StepWeatherParticles(0.05F, 0U);
    std::array<RenderDynamicLight, 16> lights{};
    const std::size_t n_lights = FillParticleLights(lights.data(), lights.size());
    CHECK(n_lights == kMaxWeatherParticleLights);
    CHECK(HasActiveParticleLights());

    // Step past lifetime (respecting kMaxDtSec = 0.1F clamp) so particles expire via swap-remove.
    for (int i = 0; i < 6; ++i)
    {
        StepWeatherParticles(0.1F, 0U);
    }
    CHECK(ActiveParticleCount() == 0U);
    CHECK(!HasActiveParticleLights());

    // Verify Effect particles emit strictly before EffectFront particles.
    CHECK(EmitParticles({
              .kind = ParticleKind::Snow,
              .layer = ParticleLayer::EffectFront,
              .count = 1U,
              .life_sec = 2.0F,
              .color_rgb = 0x00FF00U,
          }) == 1U);
    CHECK(EmitParticles({
              .kind = ParticleKind::ChrysmSparkle,
              .layer = ParticleLayer::Effect,
              .count = 1U,
              .life_sec = 2.0F,
              .emissive = 1.5F,
              .color_rgb = 0x0000FFU,
          }) == 1U);

    StepWeatherParticles(0.1F, 0U);
    std::array<WeatherParticleVertex, 24> verts{};
    const std::size_t vcount = FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
    CHECK(vcount == 2U * kVerticesPerWeatherParticle);
    if (vcount == 2U * kVerticesPerWeatherParticle)
    {
        // First 6 vertices belong to Effect (ChrysmSparkle), next 6 to EffectFront (Snow).
        CHECK(verts[0].kind == doctest::Approx(static_cast<float>(ParticleKind::ChrysmSparkle)));
        CHECK(verts[kVerticesPerWeatherParticle].kind ==
              doctest::Approx(static_cast<float>(ParticleKind::Snow)));
    }

    // Hard disable in --vanilla clears and blocks spawning.
    SetWeatherOverride(MakeDefaultWeatherConfig(WeatherPreset::Storm, 1.5F));
    SetWeatherVanillaDisabled(true);
    CHECK(!HasActiveWeatherParticles());
    CHECK(ActiveParticleCount() == 0U);
    CHECK(EmitParticles({.kind = ParticleKind::Ember, .count = 4U}) == 0U);
    StepWeatherParticles(0.016F, 0U);
    CHECK(ActiveParticleCount() == 0U);

    SetWeatherVanillaDisabled(false);
    ClearWeatherModOverrides();
}

} // namespace
