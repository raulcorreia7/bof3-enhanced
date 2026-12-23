#include "platform/video/quad_geometry.h"
#include "platform/video/render_overrides.h"
#include "platform/video/weather_particles.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <limits>
#include <span>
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

    constexpr std::array<std::string_view, 14> kKinds = {
        "rain",         "rain_splash",    "snow",       "firefly",       "ember",
        "desert_sand",  "chrysm_sparkle", "leaf_petal", "flame_cinder",  "frost_shard",
        "arcane_spark", "holy_mote",      "aura_mote",  "shimmer_glint",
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
    const auto& area_override = table.area_overrides[42];
    CHECK(area_override.has_value());
    if (area_override.has_value())
    {
        CHECK(area_override->preset == WeatherPreset::Embers);
        CHECK(area_override->light_gain == doctest::Approx(2.0F));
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
    constexpr std::size_t kExpectedQuads = 2U;
    constexpr std::size_t kExpectedVerts = kExpectedQuads * kVerticesPerWeatherParticle;
    constexpr float kTestViewW = 320.0F;
    constexpr float kTestViewH = 240.0F;
    static_assert(kVerticesPerWeatherParticle == kQuadVertices);
    static_assert(kIndicesPerWeatherParticle == kQuadIndices);
    std::array<WeatherParticleVertex, kExpectedVerts + kVerticesPerWeatherParticle> verts{};
    const std::size_t vcount =
        FillParticleVertices(verts.data(), verts.size(), kTestViewW, kTestViewH);
    CHECK(vcount == kExpectedVerts);
    if (vcount == kExpectedVerts)
    {
        // First 4 vertices belong to Effect (ChrysmSparkle), next 4 to EffectFront (Snow).
        CHECK(verts[0].kind == doctest::Approx(static_cast<float>(ParticleKind::ChrysmSparkle)));
        CHECK(verts[kVerticesPerWeatherParticle].kind ==
              doctest::Approx(static_cast<float>(ParticleKind::Snow)));

        // Verify {TL, TR, BR, BL} corner winding and UVs for both indexed quads.
        for (std::size_t q = 0U; q < kExpectedQuads; ++q)
        {
            const std::size_t base = q * kVerticesPerWeatherParticle;
            const WeatherParticleVertex& tl = verts[base + kQuadCornerTL];
            const WeatherParticleVertex& tr = verts[base + kQuadCornerTR];
            const WeatherParticleVertex& br = verts[base + kQuadCornerBR];
            const WeatherParticleVertex& bl = verts[base + kQuadCornerBL];
            CHECK(tl.u == doctest::Approx(0.0F));
            CHECK(tl.v == doctest::Approx(0.0F));
            CHECK(tr.u == doctest::Approx(1.0F));
            CHECK(tr.v == doctest::Approx(0.0F));
            CHECK(br.u == doctest::Approx(1.0F));
            CHECK(br.v == doctest::Approx(1.0F));
            CHECK(bl.u == doctest::Approx(0.0F));
            CHECK(bl.v == doctest::Approx(1.0F));
            CHECK(tl.x == doctest::Approx(bl.x));
            CHECK(tr.x == doctest::Approx(br.x));
            CHECK(tl.x < tr.x);
            CHECK(tl.y == doctest::Approx(tr.y));
            CHECK(bl.y == doctest::Approx(br.y));
            CHECK(tl.y < bl.y);
            CHECK(tl.kind == doctest::Approx(tr.kind));
            CHECK(tr.kind == doctest::Approx(br.kind));
            CHECK(br.kind == doctest::Approx(bl.kind));
        }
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

TEST_CASE("weather_particles: character micro mote kinds emit valid quads on Effect layer")
{
    ClearWeatherModOverrides();
    SetWeatherVanillaDisabled(false);
    SeedWeatherParticles(4242U);

    CHECK(EmitParticles({.kind = ParticleKind::AuraMote,
                         .layer = ParticleLayer::Effect,
                         .count = 2U,
                         .life_sec = 0.8F,
                         .emissive = 0.4F}) == 2U);
    CHECK(EmitParticles({.kind = ParticleKind::ShimmerGlint,
                         .layer = ParticleLayer::Effect,
                         .count = 3U,
                         .life_sec = 0.8F,
                         .emissive = 0.55F}) == 3U);
    StepWeatherParticles(0.1F, 0U);
    std::array<WeatherParticleVertex, 5U * kVerticesPerWeatherParticle> verts{};
    const std::size_t n = FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
    CHECK(n == 5U * kVerticesPerWeatherParticle);
    bool saw_aura = false;
    bool saw_glint = false;
    for (std::size_t i = 0U; i < n; i += kVerticesPerWeatherParticle)
    {
        if (verts[i].kind == doctest::Approx(static_cast<float>(ParticleKind::AuraMote)))
        {
            saw_aura = true;
        }
        if (verts[i].kind == doctest::Approx(static_cast<float>(ParticleKind::ShimmerGlint)))
        {
            saw_glint = true;
        }
    }
    CHECK(saw_aura);
    CHECK(saw_glint);
    ClearWeatherModOverrides();
}

TEST_CASE("quad_geometry: FillQuadIndices fills u16/u32 and guards overflow and short spans")
{
    constexpr std::size_t kTwoQuads = 2U;
    constexpr std::size_t kTwoQuadIndices = kTwoQuads * kQuadIndices;
    constexpr std::size_t kBaseVertex = 10U;
    constexpr std::size_t kU16Max = std::numeric_limits<std::uint16_t>::max();
    constexpr std::size_t kU32Max = std::numeric_limits<std::uint32_t>::max();
    constexpr std::size_t kU16LastValidBase = kU16Max - kQuadLastCornerIndex;
    constexpr std::size_t kU32LastValidBase = kU32Max - kQuadLastCornerIndex;
    constexpr std::size_t kU16MaxQuads = (kU16Max / kQuadVertices) + 1U;

    constexpr std::array<std::uint16_t, kTwoQuadIndices> kConstexprU16 = []()
    {
        std::array<std::uint16_t, kTwoQuadIndices> buf{};
        (void)FillQuadIndices(std::span<std::uint16_t>(buf), kTwoQuads);
        return buf;
    }();
    static_assert(kConstexprU16 == std::array<std::uint16_t, kTwoQuadIndices>{
                                       0U, 1U, 2U, 0U, 2U, 3U, 4U, 5U, 6U, 4U, 6U, 7U});

    // u16 with non-zero base vertex
    std::array<std::uint16_t, kTwoQuadIndices> idx16{};
    CHECK(FillQuadIndices(std::span<std::uint16_t>(idx16), kTwoQuads, kBaseVertex) ==
          kTwoQuadIndices);
    const std::array<std::uint16_t, kTwoQuadIndices> expected16 = {
        10U, 11U, 12U, 10U, 12U, 13U, 14U, 15U, 16U, 14U, 16U, 17U,
    };
    CHECK(idx16 == expected16);

    // u32 with non-zero base vertex
    std::array<std::uint32_t, kTwoQuadIndices> idx32{};
    CHECK(FillQuadIndices(std::span<std::uint32_t>(idx32), kTwoQuads, kBaseVertex) ==
          kTwoQuadIndices);
    const std::array<std::uint32_t, kTwoQuadIndices> expected32 = {
        10U, 11U, 12U, 10U, 12U, 13U, 14U, 15U, 16U, 14U, 16U, 17U,
    };
    CHECK(idx32 == expected32);

    // Zero count and short-span guards
    constexpr std::uint16_t kSentinel16 = 0xBEEFU;
    idx16.fill(kSentinel16);
    CHECK(FillQuadIndices(std::span<std::uint16_t>(idx16), 0U) == 0U);
    CHECK(FillQuadIndices(std::span<std::uint16_t>(idx16).first(kQuadIndices - 1U), 1U) == 0U);
    CHECK(FillQuadIndices(std::span<std::uint16_t>(idx16).first(kTwoQuadIndices - 1U), kTwoQuads) ==
          0U);
    CHECK(idx16[0] == kSentinel16);

    // u16 overflow boundary
    std::array<std::uint16_t, kQuadIndices> edge16{};
    CHECK(FillQuadIndices(std::span<std::uint16_t>(edge16), 1U, kU16LastValidBase) == kQuadIndices);
    CHECK(edge16[kQuadCornerBR] == static_cast<std::uint16_t>(kU16Max - 1U));
    CHECK(edge16.back() == static_cast<std::uint16_t>(kU16Max));
    CHECK(FillQuadIndices(std::span<std::uint16_t>(edge16), 1U, kU16LastValidBase + 1U) == 0U);
    CHECK(FillQuadIndices(std::span<std::uint16_t>(edge16), 1U, kU16Max) == 0U);
    CHECK(FillQuadIndices(std::span<std::uint16_t>(edge16), kU16MaxQuads + 1U, 0U) == 0U);

    // u32 overflow boundary
    std::array<std::uint32_t, kQuadIndices> edge32{};
    CHECK(FillQuadIndices(std::span<std::uint32_t>(edge32), 1U, kU32LastValidBase) == kQuadIndices);
    CHECK(edge32.back() == static_cast<std::uint32_t>(kU32Max));
    CHECK(FillQuadIndices(std::span<std::uint32_t>(edge32), 1U, kU32LastValidBase + 1U) == 0U);
    CHECK(FillQuadIndices(std::span<std::uint32_t>(edge32), 1U, kU32Max) == 0U);
}

} // namespace
