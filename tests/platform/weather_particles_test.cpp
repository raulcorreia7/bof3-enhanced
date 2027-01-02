#include "compat/psx/gpu/scene.h"
#include "engine/platform/video/quad_geometry.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <limits>
#include <numbers>
#include <span>
#include <string_view>
#include <utility>

namespace
{
using namespace platform;
using namespace platform::gfx;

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

    constexpr std::array<std::string_view, kParticleKindCount> kKinds = {
        "rain",          "rain_splash",    "snow",        "firefly",       "ember",
        "desert_sand",   "chrysm_sparkle", "leaf_petal",  "flame_cinder",  "frost_shard",
        "arcane_spark",  "holy_mote",      "aura_mote",   "shimmer_glint", "light_beam",
        "star_glimmer",  "slash_arc",      "impact_ring", "claw_rend",     "lightning_bolt",
        "venom_bubble",  "void_wisp",      "rock_debris", "water_droplet", "sacred_sigil",
        "status_spiral", "sound_wave",     "shield_hex",  "dust_mote",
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
    CHECK(FindParticleKind("beam") == ParticleKind::LightBeam);
    CHECK(FindParticleKind("glimmer") == ParticleKind::StarGlimmer);
    CHECK(!FindParticleKind("nonexistent_kind").has_value());
}

TEST_CASE("weather_particles: changing skies follow the outdoor clock across stops and wraps")
{
    FieldEnvironment env{};
    env.frame = 1800U;
    CHECK(WeatherStrength(env, 0) == 0.0F);
    CHECK(WeatherStrength(env, 2) == 1.0F);
    CHECK(WeatherStrength(env, kShowersMode) == 0.0F);
    env.flags = SceneEnvFlagHasClock | SceneEnvFlagPaused;
    for (const float expected : {1.0F, 0.5F, 0.0F, 0.5F, 1.0F})
    {
        CHECK(WeatherStrength(env, kShowersMode) == expected);
        env.frame += 137U;
        CHECK(WeatherStrength(env, kShowersMode) == expected);
        env.clock_tick += 900U;
    }
}

TEST_CASE("weather_particles: wind scales consistently and only ambient drops retire on exit")
{
    ClearWeatherModOverrides();
    SetWeatherVanillaDisabled(false);
    auto config = MakeDefaultWeatherConfig(WeatherPreset::Rain, 1.25F);
    config.wind_x = -0.35F;
    config.wind_y = 0.85F;
    // The same seeded raindrop travels by the configured wind in normalized units.
    const auto drop = [](WeatherConfig rain, float scale)
    {
        ClearParticles();
        SeedWeatherParticles(712U);
        SetWeatherOverride(rain);
        StepWeatherParticles(0.1F);
        std::array<WeatherParticleVertex, kVerticesPerWeatherParticle> quad{};
        CHECK(FillParticleVertices(quad.data(), quad.size(), 320.0F * scale, 240.0F * scale) ==
              quad.size());
        return quad;
    };
    const auto normal = drop(config, 1.0F);
    const auto doubled = drop(config, 2.0F);
    CHECK(normal[kQuadCornerTL].x > normal[kQuadCornerBL].x);
    for (std::size_t i = 0; i < normal.size(); ++i)
    {
        CHECK(doubled[i].x == doctest::Approx(normal[i].x * 2.0F));
        CHECK(doubled[i].y == doctest::Approx(normal[i].y * 2.0F));
    }
    auto calm = config;
    calm.wind_y = 0.0F;
    const auto still = drop(calm, 1.0F);
    const auto center_y = [](const auto& quad)
    { return 0.5F * (quad[kQuadCornerTL].y + quad[kQuadCornerBR].y); };
    CHECK(center_y(normal) - center_y(still) == doctest::Approx(0.85F * 0.1F * 240.0F));

    // A matching sky continues across the seam even before the next spawn.
    StepWeatherParticles(0.0001F, 8U);
    CHECK(ActiveParticleCount() > 0U);

    // Indoor rooms retire ambient weather and preserve independent combat bursts.
    CHECK(EmitParticles({.kind = ParticleKind::HolyMote, .count = 1U, .life_sec = 2.0F}) == 1U);
    SetAreaWeatherOverride(9U, {});
    StepWeatherParticles(0.05F, 9U);
    CHECK(ActiveParticleCount() == 1U);

    // Scripted weather takes priority over the built-in setting, including an explicit clear.
    SetBuiltinWeather({}, kShowersMode, 2);
    CHECK(GetEffectiveWeather(9U).preset == WeatherPreset::Clear);
    ClearWeatherModOverrides();
    CHECK(GetEffectiveWeather().preset == WeatherPreset::Rain);
    StepWeatherParticles(0.1F);
    CHECK(ActiveParticleCount() > 0U);
    SetBuiltinWeather({}, 0, 0);
    StepWeatherParticles(0.1F);
    CHECK(ActiveParticleCount() == 0U);
}

TEST_CASE("weather_particles: dust and sand stay fine, sparse and translucent")
{
    SetWeatherVanillaDisabled(false);
    ClearWeatherModOverrides();
    std::array<WeatherParticleVertex, 64U * kVerticesPerWeatherParticle> vertices{};
    for (const auto preset : {WeatherPreset::Dust, WeatherPreset::Sandstorm})
    {
        const bool dust = preset == WeatherPreset::Dust;
        SeedWeatherParticles(712U);
        SetWeatherOverride(MakeDefaultWeatherConfig(preset));
        for (int frame = 0; frame < 60; ++frame)
        {
            StepWeatherParticles(1.0F / 60.0F);
        }
        CHECK(ActiveParticleCount() >= (dust ? 15U : 53U));
        CHECK(ActiveParticleCount() <= (dust ? 16U : 54U));
        const auto count = FillParticleVertices(vertices.data(), vertices.size(), 320.0F, 240.0F);
        CHECK(count > 0U);
        std::array<bool, 3> planes{};
        for (std::size_t i = 0; i < count; i += kVerticesPerWeatherParticle)
        {
            const auto& corner = vertices[i];
            const auto side = [&](std::size_t index)
            {
                return std::hypot(vertices[i + index].x - corner.x,
                                  vertices[i + index].y - corner.y);
            };
            const float width = side(kQuadCornerTR);
            const float height = side(kQuadCornerBL);
            CHECK(corner.a <= (dust ? 0.16F : 0.22F));
            CHECK(corner.emissive == 0.0F);
            if (dust)
            {
                CHECK(width == doctest::Approx(height).epsilon(0.001));
                CHECK(width >= 1.2F);
                CHECK(width <= 2.6F);
                continue;
            }
            CHECK(width / height == doctest::Approx(16.0F / 1.3F).epsilon(0.001));
            planes[width < 14.0F ? 0U : (width < 18.0F ? 1U : 2U)] = true;
        }
        if (!dust)
        {
            CHECK((planes[0] && planes[1] && planes[2]));
        }
    }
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

    // A fully transparent spawn has no light until its first visible frame.
    CHECK_FALSE(HasActiveParticleLights());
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

    // Light identity follows the surviving emitter through a swap removal.
    for (const float life : {0.15F, 1.0F})
    {
        CHECK(EmitParticles({.kind = ParticleKind::FlameCinder,
                             .count = 1U,
                             .speed = 0.0F,
                             .life_sec = life,
                             .emissive = 1.0F}) == 1U);
    }
    StepWeatherParticles(0.05F);
    CHECK(FillParticleLights(lights.data(), lights.size()) == 2U);
    const auto survivor = lights[1].id;
    CHECK(survivor != lights[0].id);
    StepWeatherParticles(0.1F);
    CHECK(FillParticleLights(lights.data(), lights.size()) == 1U);
    CHECK(lights[0].id == survivor);
    ClearParticles();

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

TEST_CASE("a finished optional burst leaves the next scene particles unchanged")
{
    const auto sample = [](bool burst)
    {
        SetWeatherVanillaDisabled(false);
        ClearWeatherModOverrides();
        ClearParticles();
        SeedWeatherParticles(4242U);
        if (burst)
        {
            CHECK(EmitParticles({.count = 2U, .life_sec = 0.05F, .authored = true}) == 2U);
        }
        StepWeatherParticles(0.1F, 0U);
        CHECK(ActiveParticleCount() == 0U);
        CHECK(EmitParticles({.count = 1U}) == 1U);
        StepWeatherParticles(0.05F, 0U);
        std::array<WeatherParticleVertex, kVerticesPerWeatherParticle> verts{};
        CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) == verts.size());
        ClearParticles();
        return std::pair{verts.front().x, verts.front().y};
    };
    CHECK(sample(false) == sample(true));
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

TEST_CASE("weather_particles: Oklab shift, rotated quads, camera anchor, empty-pool weather, "
          "and top-8 widescreen lights")
{
    ClearWeatherModOverrides();
    SetWeatherVanillaDisabled(false);
    SeedWeatherParticles(777U);

    // Empty-pool weather reports active and spawns particles on step.
    SetWeatherOverride(MakeDefaultWeatherConfig(WeatherPreset::Rain, 1.0F));
    CHECK(ActiveParticleCount() == 0U);
    CHECK(HasActiveWeatherParticles(0U));
    StepWeatherParticles(0.05F, 0U);
    CHECK(ActiveParticleCount() > 0U);
    ClearWeatherOverride();
    ClearParticles();

    // Oklab lifetime shift and alpha_scale.
    CHECK(EmitParticles({.kind = ParticleKind::LightBeam,
                         .layer = ParticleLayer::EffectFront,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .size = 1.0F,
                         .life_sec = 1.0F,
                         .color_rgb = 0xFF0000U,
                         .end_color_rgb = 0x0080FFU,
                         .alpha_scale = 0.5F}) == 1U);
    StepWeatherParticles(0.5F, 0U);
    std::array<WeatherParticleVertex, 8> verts{};
    const std::size_t vc = FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F);
    CHECK(vc == kVerticesPerWeatherParticle);
    CHECK(verts[0].kind == doctest::Approx(static_cast<float>(ParticleKind::LightBeam)));
    CHECK(verts[0].b > 0.2F);
    CHECK(verts[0].a < 0.4F);
    ClearParticles();

    // Velocity-aligned rotated quad produces non-axis-aligned corners.
    CHECK(EmitParticles({.kind = ParticleKind::ShimmerGlint,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.5F,
                         .life_sec = 1.0F,
                         .dir_angle_rad = 0.785398F,
                         .cone_half_angle_rad = 0.0F,
                         .velocity_aligned = true}) == 1U);
    StepWeatherParticles(0.05F, 0U);
    CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) ==
          kVerticesPerWeatherParticle);
    CHECK(verts[kQuadCornerTL].x != doctest::Approx(verts[kQuadCornerBL].x));
    ClearParticles();

    // world_anchored particles shift opposite camera pan; screen-anchored particles do not.
    CHECK(EmitParticles({.kind = ParticleKind::StarGlimmer,
                         .layer = ParticleLayer::Effect,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .life_sec = 2.0F,
                         .world_anchored = true}) == 1U);
    CHECK(EmitParticles({.kind = ParticleKind::AuraMote,
                         .layer = ParticleLayer::EffectFront,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .life_sec = 2.0F,
                         .world_anchored = false}) == 1U);
    StepWeatherParticles(0.1F, 0U, 0.1F, 0.0F);
    CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) ==
          2U * kVerticesPerWeatherParticle);
    const float anchored_cx = 0.5F * (verts[0].x + verts[1].x);
    const float screen_cx =
        0.5F * (verts[kVerticesPerWeatherParticle].x + verts[kVerticesPerWeatherParticle + 1].x);
    CHECK(anchored_cx < 140.0F);
    CHECK(screen_cx == doctest::Approx(160.0F).epsilon(0.01));
    // World-anchored bursts survive same-area weather changes but clear on area transitions,
    // while screen-space particles persist.
    SetWeatherOverride(MakeDefaultWeatherConfig(WeatherPreset::Rain, 1.0F));
    StepWeatherParticles(0.05F, 0U);
    ClearWeatherOverride();
    StepWeatherParticles(0.05F, 0U);
    CHECK(ActiveParticleCount() == 2U);
    StepWeatherParticles(0.05F, 5U);
    CHECK(ActiveParticleCount() == 1U);
    ClearParticles();

    // Top-8 brightest selection and widescreen logical X alignment.
    for (int i = 0; i < 12; ++i)
    {
        CHECK(EmitParticles({.kind = ParticleKind::Ember,
                             .count = 1U,
                             .origin_x = 0.25F,
                             .origin_y = 0.5F,
                             .spread_x = 0.0F,
                             .spread_y = 0.0F,
                             .speed = 0.0F,
                             .life_sec = 2.0F,
                             .emissive = 0.40F,
                             .color_rgb = 0x444444U}) == 1U);
    }
    for (int i = 0; i < 4; ++i)
    {
        CHECK(EmitParticles({.kind = ParticleKind::FlameCinder,
                             .count = 1U,
                             .origin_x = 0.5F,
                             .origin_y = 0.5F,
                             .spread_x = 0.0F,
                             .spread_y = 0.0F,
                             .speed = 0.0F,
                             .life_sec = 2.0F,
                             .emissive = 1.60F,
                             .color_rgb = 0xFFE8A0U}) == 1U);
    }
    for (int s = 0; s < 8; ++s)
    {
        StepWeatherParticles(0.05F, 0U);
    }
    SetWeatherLogicalViewWidth(426.0F);
    std::array<RenderDynamicLight, 12> lights{};
    CHECK(FillParticleLights(lights.data(), lights.size()) == kMaxWeatherParticleLights);
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        CHECK(lights[i].x == doctest::Approx(160.0F).epsilon(0.02));
        CHECK(lights[i].intensity >= lights[4].intensity);
    }
    SetWeatherLogicalViewWidth(320.0F);
    ClearWeatherModOverrides();
}

TEST_CASE("visual fx system palettes, coordinate mapping, and motif choreographer")
{
    ClearWeatherModOverrides();
    ClearParticles();
    ClearRenderLightImpulses();
    SetRenderImpulsesEnabled(true);
    SetWeatherVanillaDisabled(false);

    // Retail elemental signatures cover all elemental masks and non-elemental fallback.
    CHECK(ResolveElementalSignature(1U << 0U).primary_kind == ParticleKind::FlameCinder);
    CHECK(ResolveElementalSignature(1U << 1U).primary_kind == ParticleKind::FrostShard);
    CHECK(ResolveElementalSignature(1U << 2U).primary_kind == ParticleKind::ArcaneSpark);
    CHECK(ResolveElementalSignature(1U << 3U).primary_kind == ParticleKind::DesertSand);
    CHECK(ResolveElementalSignature(1U << 4U).primary_kind == ParticleKind::LeafPetal);
    CHECK(ResolveElementalSignature(1U << 5U).primary_kind == ParticleKind::HolyMote);
    CHECK(ResolveElementalSignature(1U << 6U).primary_kind == ParticleKind::ChrysmSparkle);
    CHECK(ResolveElementalSignature(1U << 7U).primary_kind == ParticleKind::ChrysmSparkle);
    CHECK(ResolveElementalSignature(1U << 8U).primary_kind == ParticleKind::ChrysmSparkle);
    CHECK(ResolveElementalSignature(0U).shader_element_hint == doctest::Approx(0.0F));
    CHECK(ResolveElementalSignature(0U).impulse_preset == LightImpulsePreset::Custom);
    CHECK(ResolveElementalSignature(0U).primary_kind == ParticleKind::StarGlimmer);
    CHECK(ResolveElementalSignature(0U).accent_kind == ParticleKind::LightBeam);

    // Canonical Dragon/Weretiger and stat-buff aura signatures.
    for (std::uint8_t f = 0U; f < static_cast<std::uint8_t>(kDragonFormPaletteCount); ++f)
    {
        const PigmentPair p = ResolveDragonFormPigment(f);
        CHECK(p.start_rgb != 0U);
        CHECK(p.end_rgb != 0U);
        BattleCombatantVisual c{};
        c.aura_flags = SceneAuraActive | SceneAuraDragonForm;
        c.form_or_stat_hint = f;
        const CombatantAuraSignature sig = ResolveCombatantAuraSignature(c);
        CHECK(sig.active);
        CHECK(sig.priority == 5);
        CHECK(sig.shader_kind == doctest::Approx(3.0F));
        CHECK(sig.pigment.start_rgb == p.start_rgb);
        c.form_or_stat_hint = static_cast<std::uint8_t>(f | SceneCombatantEnemyFlag);
        const CombatantAuraSignature enemy_sig = ResolveCombatantAuraSignature(c);
        CHECK(enemy_sig.priority == sig.priority);
        CHECK(enemy_sig.shader_kind == doctest::Approx(sig.shader_kind));
        CHECK(enemy_sig.pigment.start_rgb == sig.pigment.start_rgb);
        CHECK(enemy_sig.pigment.end_rgb == sig.pigment.end_rgb);
    }
    BattleCombatantVisual ward{};
    ward.aura_flags = SceneAuraActive | SceneAuraWardBarrier;
    CHECK(ResolveCombatantAuraSignature(ward).priority == 4);
    CHECK(ResolveCombatantAuraSignature(ward).shader_kind == doctest::Approx(2.0F));

    BattleCombatantVisual learn{};
    learn.aura_flags = SceneAuraActive | SceneAuraStanceFocus;
    learn.form_or_stat_hint = 11U;
    CHECK(ResolveCombatantAuraSignature(learn).priority == 3);
    CHECK(ResolveCombatantAuraSignature(learn).beam_strength == doctest::Approx(1.0F));

    for (std::uint8_t s = 0U; s < static_cast<std::uint8_t>(kStatBuffPaletteCount); ++s)
    {
        BattleCombatantVisual buff{};
        buff.aura_flags = SceneAuraActive | SceneAuraStatBuff;
        buff.form_or_stat_hint = s;
        const CombatantAuraSignature sig = ResolveCombatantAuraSignature(buff);
        CHECK(sig.priority == 2);
        CHECK(sig.pigment.start_rgb == ResolveStatBuffPigment(s).start_rgb);
        buff.form_or_stat_hint = static_cast<std::uint8_t>(s | SceneCombatantEnemyFlag);
        const CombatantAuraSignature enemy_sig = ResolveCombatantAuraSignature(buff);
        CHECK(enemy_sig.priority == sig.priority);
        CHECK(enemy_sig.shader_kind == doctest::Approx(sig.shader_kind));
        CHECK(enemy_sig.pigment.start_rgb == sig.pigment.start_rgb);
    }

    // Coordinate mapping and trajectory angles.
    const VisualViewportCoord a = MapScreenToVisualCoord(100.0F, 120.0F);
    const VisualViewportCoord b = MapScreenToVisualCoord(220.0F, 120.0F);
    CHECK(b.norm_x > a.norm_x);
    CHECK(ComputeVisualTrajectoryAngle(a, b, -1.0F) == doctest::Approx(0.0F).epsilon(0.001));
    CHECK(ComputeVisualTrajectoryAngle(a, a, -1.0F) == doctest::Approx(-1.0F).epsilon(0.001));
    CHECK(VisualIntensityScale(0) == doctest::Approx(0.0F));
    CHECK(VisualIntensityScale(2) == doctest::Approx(1.0F));

    // Multi-channel motif dispatch: particles + cascade + impulse, flash_muted, and vanilla gate.
    VisualMotifDesc motif =
        MakePillarAndGlimmerMotif(a, {0xFFF4C8U, 0x7AE4FFU}, 2U, 3U, 0.40F, 0.70F, false);
    motif.luminance = VisualLuminanceTier::ElementalGlow;
    motif.custom_impulse_rgb = 0xFFE8A0U;
    motif.custom_impulse_radius = 48.0F;
    motif.custom_impulse_peak = 0.24F;
    const VisualDispatchResult full = DispatchVisualMotif(motif, false);
    CHECK(full.emitted_particles == 5U);
    CHECK(full.impulse_id != 0U);
    CHECK(ActiveRenderLightImpulseCount() == 1U);

    ClearParticles();
    ClearRenderLightImpulses();
    const VisualDispatchResult muted = DispatchVisualMotif(motif, true);
    CHECK(muted.emitted_particles == 0U);
    CHECK(muted.impulse_id == 0U);
    CHECK(!muted.wave_triggered);
    CHECK(ActiveRenderLightImpulseCount() == 0U);

    SetWeatherVanillaDisabled(true);
    const VisualDispatchResult vanilla = DispatchVisualMotif(motif, false);
    CHECK(vanilla.emitted_particles == 0U);
    CHECK(vanilla.impulse_id == 0U);
    SetWeatherVanillaDisabled(false);

    // VisualDispatchGates orthogonality across particles, impulses, and battle waves.
    ClearParticles();
    ClearRenderLightImpulses();
    ClearBattleImpactPulses();
    motif.trigger_wave = true;
    motif.wave = {.screen_x = 120.0F,
                  .screen_y = 120.0F,
                  .intensity = 0.8F,
                  .radius = 48.0F,
                  .duration_sec = 0.25F,
                  .color_rgb = 0xFFE89AU,
                  .shockwave = true};
    const VisualDispatchResult wave_only = DispatchVisualMotif(
        motif,
        VisualDispatchGates{.allow_particles = false, .allow_impulses = true, .allow_waves = true});
    CHECK(wave_only.emitted_particles == 0U);
    CHECK(wave_only.impulse_id != 0U);
    CHECK(wave_only.wave_triggered);
    CHECK(ActiveRenderLightImpulseCount() == 1U);

    ClearParticles();
    ClearRenderLightImpulses();
    ClearBattleImpactPulses();
    const VisualDispatchResult particles_only = DispatchVisualMotif(
        motif, VisualDispatchGates{
                   .allow_particles = true, .allow_impulses = false, .allow_waves = false});
    CHECK(particles_only.emitted_particles == 5U);
    CHECK(particles_only.impulse_id == 0U);
    CHECK(!particles_only.wave_triggered);

    // Explicit semantic aura shader kinds (1..7) for organic character-wrapping auras.
    BattleCombatantVisual poisoned{};
    poisoned.aura_flags = SceneAuraActive;
    poisoned.status_flags = 1U << 7U;
    const CombatantAuraSignature ps = ResolveCombatantAuraSignature(poisoned);
    CHECK(ps.active);
    CHECK(ps.priority == 1);
    CHECK(ps.shader_kind == doctest::Approx(5.0F));
    CHECK(ps.beam_strength == doctest::Approx(0.0F));

    BattleCombatantVisual probe{};
    probe.aura_flags = SceneAuraActive | SceneAuraStatBuff;
    CHECK(ResolveCombatantAuraSignature(probe).shader_kind == doctest::Approx(1.0F));
    probe.aura_flags = SceneAuraActive | SceneAuraWardBarrier;
    CHECK(ResolveCombatantAuraSignature(probe).shader_kind == doctest::Approx(2.0F));
    probe.aura_flags = SceneAuraActive | SceneAuraDragonForm;
    CHECK(ResolveCombatantAuraSignature(probe).shader_kind == doctest::Approx(3.0F));
    probe.aura_flags = SceneAuraActive;
    probe.status_flags = 1U << 2U; // Paralysis
    CHECK(ResolveCombatantAuraSignature(probe).shader_kind == doctest::Approx(4.0F));
    probe.status_flags = 1U << 6U; // Sleep
    CHECK(ResolveCombatantAuraSignature(probe).shader_kind == doctest::Approx(7.0F));
    probe.status_flags = 0U;
    probe.aura_flags = SceneAuraActive | SceneAuraRegen;
    CHECK(ResolveCombatantAuraSignature(probe).shader_kind == doctest::Approx(6.0F));

    ClearBattleImpactPulses();
    ClearParticles();
    ClearRenderLightImpulses();
    ClearWeatherModOverrides();
}

TEST_CASE("weather_particles: animated_lifetime fractional kind encoding preserves integer round")
{
    ClearWeatherModOverrides();
    SetWeatherVanillaDisabled(false);
    SeedWeatherParticles(777U);

    // Unflagged particle stays exact integer kind and keeps raw logical pixel size.
    CHECK(EmitParticles({.kind = ParticleKind::FlameCinder,
                         .layer = ParticleLayer::Effect,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .size = 1.0F,
                         .life_sec = 1.0F,
                         .animated_lifetime = false}) == 1U);
    StepWeatherParticles(0.05F);
    std::array<WeatherParticleVertex, 16> verts{};
    CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) ==
          kVerticesPerWeatherParticle);
    CHECK(verts[0].kind == doctest::Approx(static_cast<float>(ParticleKind::FlameCinder)));
    const float unflagged_w_1x = verts[1].x - verts[0].x;
    CHECK(FillParticleVertices(verts.data(), verts.size(), 640.0F, 480.0F) ==
          kVerticesPerWeatherParticle);
    CHECK((verts[1].x - verts[0].x) == doctest::Approx(unflagged_w_1x));

    // Flagged regular and velocity-aligned rotated quads encode 0.125 + 0.25 * (life/max_life)
    // and scale with max(1, view_h / 240) with readable ClawRend/SlashArc height.
    ClearParticles();
    CHECK(EmitParticles({.kind = ParticleKind::SlashArc,
                         .layer = ParticleLayer::Effect,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .size = 0.45F,
                         .life_sec = 0.4F,
                         .velocity_aligned = false,
                         .animated_lifetime = true}) == 1U);
    CHECK(EmitParticles({.kind = ParticleKind::ClawRend,
                         .layer = ParticleLayer::EffectFront,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.4F,
                         .size = 0.45F,
                         .life_sec = 0.4F,
                         .dir_angle_rad = 0.0F,
                         .cone_half_angle_rad = 0.0F,
                         .velocity_aligned = true,
                         .animated_lifetime = true}) == 1U);

    StepWeatherParticles(0.05F);
    CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) ==
          2U * kVerticesPerWeatherParticle);
    const float frac_early = 0.125F + (0.25F * (0.05F / 0.4F));
    CHECK(verts[0].kind ==
          doctest::Approx(static_cast<float>(ParticleKind::SlashArc) + frac_early));
    CHECK(verts[kVerticesPerWeatherParticle].kind ==
          doctest::Approx(static_cast<float>(ParticleKind::ClawRend) + frac_early));
    const float slash_h_1x = std::abs(verts[2].y - verts[0].y);
    const float claw_h_1x =
        std::abs(verts[kVerticesPerWeatherParticle + 2].y - verts[kVerticesPerWeatherParticle].y);
    CHECK(slash_h_1x >= 6.0F);
    CHECK(claw_h_1x >= 6.0F);

    CHECK(FillParticleVertices(verts.data(), verts.size(), 640.0F, 480.0F) ==
          2U * kVerticesPerWeatherParticle);
    CHECK(std::abs(verts[2].y - verts[0].y) == doctest::Approx(slash_h_1x * 2.0F));
    CHECK(std::abs(verts[kVerticesPerWeatherParticle + 2].y -
                   verts[kVerticesPerWeatherParticle].y) == doctest::Approx(claw_h_1x * 2.0F));

    StepWeatherParticles(0.1F);
    CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) ==
          2U * kVerticesPerWeatherParticle);
    const float expected_frac = 0.125F + (0.25F * (0.15F / 0.4F));
    CHECK(verts[0].kind ==
          doctest::Approx(static_cast<float>(ParticleKind::SlashArc) + expected_frac));
    CHECK(verts[kVerticesPerWeatherParticle].kind ==
          doctest::Approx(static_cast<float>(ParticleKind::ClawRend) + expected_frac));
    CHECK(static_cast<int>(verts[0].kind + 0.5F) == static_cast<int>(ParticleKind::SlashArc));
    CHECK(static_cast<int>(verts[kVerticesPerWeatherParticle].kind + 0.5F) ==
          static_cast<int>(ParticleKind::ClawRend));

    // A diagonal cast covers the same logical pixels from 4:3 through 4:1.
    const auto cast_offset = [&verts](float width, bool combat)
    {
        ClearParticles();
        SeedWeatherParticles(777U);
        SetWeatherLogicalViewWidth(width);
        CHECK(EmitParticles({.kind = ParticleKind::SlashArc,
                             .count = 1U,
                             .spread_x = 0.08F,
                             .spread_y = 0.0F,
                             .speed = 0.25F,
                             .dir_angle_rad = std::numbers::pi_v<float> * 0.25F,
                             .cone_half_angle_rad = 0.0F,
                             .velocity_aligned = true,
                             .animated_lifetime = combat}) == 1U);
        StepWeatherParticles(0.05F);
        CHECK(FillParticleVertices(verts.data(), verts.size(), width, 240.0F) ==
              kVerticesPerWeatherParticle);
        if (combat)
        {
            CHECK((verts[1].x - verts[0].x) == doctest::Approx(verts[1].y - verts[0].y));
        }
        return (verts[0].x + verts[2].x - width) * 0.5F;
    };
    const float narrow = cast_offset(320.0F, true);
    CHECK(cast_offset(854.0F, true) == doctest::Approx(narrow));
    CHECK(cast_offset(960.0F, true) == doctest::Approx(narrow));
    // The existing normalized spread and velocity of script particles stay viewport-relative.
    const float legacy = cast_offset(320.0F, false);
    CHECK(cast_offset(960.0F, false) == doctest::Approx(legacy * 3.0F));
    SetWeatherLogicalViewWidth(320.0F);

    // Oklab color-shift round-trip preserves neutral mid-gray and warm gold/orange palettes.
    ClearParticles();
    CHECK(EmitParticles({.kind = ParticleKind::Ember,
                         .layer = ParticleLayer::Effect,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .size = 1.0F,
                         .life_sec = 1.0F,
                         .color_rgb = 0x808080U,
                         .end_color_rgb = 0x909090U}) == 1U);
    StepWeatherParticles(0.05F);
    CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) ==
          kVerticesPerWeatherParticle);
    CHECK(std::abs(verts[0].b - verts[0].r) < 0.02F);
    CHECK(std::abs(verts[0].b - verts[0].g) < 0.02F);

    ClearParticles();
    CHECK(EmitParticles({.kind = ParticleKind::FlameCinder,
                         .layer = ParticleLayer::Effect,
                         .count = 1U,
                         .origin_x = 0.5F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .size = 1.0F,
                         .life_sec = 1.0F,
                         .color_rgb = 0xFFD87CU,
                         .end_color_rgb = 0xE83C18U}) == 1U);
    StepWeatherParticles(0.05F);
    CHECK(FillParticleVertices(verts.data(), verts.size(), 320.0F, 240.0F) ==
          kVerticesPerWeatherParticle);
    CHECK(verts[0].r > verts[0].g);
    CHECK(verts[0].g > verts[0].b);
    CHECK(verts[0].b < 0.60F);

    ClearParticles();
    ClearWeatherModOverrides();
}

TEST_CASE("Projected weather retains the configured sky and respects scripted particle overrides")
{
    SetWeatherVanillaDisabled(false);
    ClearWeatherModOverrides();
    constexpr int kRain = 2;
    SetBuiltinWeather({}, kRain, 2, true);
    StepWeatherParticles(0.1F);
    CHECK(GetEffectiveWeather().preset == WeatherPreset::Rain);
    CHECK_FALSE(HasActiveWeatherParticles());
    CHECK_FALSE(UsesWeatherParticlePool(0U));

    SetAreaWeatherOverride(0U, MakeDefaultWeatherConfig(WeatherPreset::Snow));
    StepWeatherParticles(0.1F);
    CHECK(UsesWeatherParticlePool(0U));
    CHECK(ActiveParticleCount() > 0U);
    SetAreaWeatherOverride(0U, {});
    StepWeatherParticles(0.1F);
    CHECK(UsesWeatherParticlePool(0U));
    CHECK(ActiveParticleCount() == 0U);
    ClearWeatherModOverrides();
    SetBuiltinWeather({}, kRain, 2);
    StepWeatherParticles(0.1F);
    CHECK(UsesWeatherParticlePool(0U));
    SetBuiltinWeather({}, 0, 0);
    ClearParticles();
}

} // namespace
