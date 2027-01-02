#include "compat/psx/gpu/scene.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/sdl/scene_lights.h"
#include "engine/platform/video/widescreen.h"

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

[[spell_rules]]
module_id = 32
suppress = false
gain = 1.5
)";
    CHECK(platform::gfx::ParseRenderOverridesTOML(kTOML, parsed));
    CHECK(platform::gfx::MergeRenderOverridesTOML(R"(
[impulses.fire]
peak_intensity = 0.75
[[spell_rules]]
id = 32
tint = 0xCC6600
)",
                                                  parsed));
    const auto idx = static_cast<std::size_t>(platform::gfx::LightImpulsePreset::Fire);
    CHECK(parsed.has_impulse_override[idx]);
    CHECK(parsed.impulse_profiles[idx].color_rgb == 0xFF6600U);
    CHECK(parsed.impulse_profiles[idx].radius == doctest::Approx(96.0F));
    CHECK(parsed.impulse_profiles[idx].peak_intensity == 0.75F);
    CHECK(parsed.spell_rules.size() == 1U);
    for (const auto& [id, spell] : parsed.spell_rules)
    {
        CHECK(id == 32U);
        CHECK(spell.suppress == false);
        CHECK(spell.gain == 1.5F);
        CHECK(spell.color_tint == 0xCC6600U);
    }
}

TEST_CASE("render lighting packs combine global defaults, area edits and live rules")
{
    using namespace platform::gfx;
    RenderOverrides pack;
    CHECK(MergeRenderOverridesTOML(R"(
[atmosphere]
fog_density = 0.1
[area.24]
region = "mine"
shadow_strength = 0.8
[[vram_rules]]
page = 11
gain = 0.25
)",
                                   pack));
    CHECK(MergeLightingDocument("global", R"(
schema = 1
[atmosphere]
weather = "rain"
ambient_color = [1, 0.5, 0]
glow_colors = [0x0000FF]
[[lights]]
id = "torch"
position = [120, 80, 4200]
radius = 45
space = "world"
)",
                                pack));
    CHECK(MergeLightingDocument("area_024", R"(
schema = 1
id = "areas/024"
[atmosphere]
time_of_day = 0.35
weather = "clear"
fog_density = 0.5
glow_colors = [0xFF8000]
[[lights]]
id = "torch"
color = [0.25, 0.5, 1]
radius = 65
[[vram_rules]]
page = 11
gain = 0
)",
                                pack));
    CHECK(MergeLightingDocument("024", R"(
schema = 1
[atmosphere]
fog_density = { clear = true }
[[lights]]
id = "torch"
intensity = 1.5
radius = "none"
)",
                                pack));
    // Load order between different documents must not freeze inherited properties.
    CHECK(MergeLightingDocument("global", R"(
schema = 1
[[lights]]
id = "torch"
radius = 55
intensity = 0.6
)",
                                pack));
    ClearRenderModOverrides();
    SetPackRenderOverrides(pack);
    const auto mine = ResolveAtmosphereForArea(24U);
    CHECK(mine.region == SceneMine);
    CHECK(mine.weather == 0);
    CHECK(mine.ambient_color == 0xFF8000U);
    CHECK(mine.fog_density == 0.1F);
    CHECK(mine.shadow_strength == 0.8F);
    CHECK(mine.day_phase == 0.35F);
    CHECK(ResolveAtmosphereForArea(25U).weather == 2);

    FieldEnvironment field{};
    field.area_id = 24U;
    auto& present = detail::ActiveGPU().present;
    auto& page = present.pages.front();
    const auto previous = page.environment;
    page.SetEnvironment(field);
    CHECK(present.GlowForPage(0U).colors[0] == 0xFF8000);
    CHECK(present.GlowForPage(0U).keys[0] == 0x021F);
    SetRenderAreaAtmosphere(24U, {.glow_colors = GlowColors{0x00FF00, -1, -1, -1}});
    CHECK(present.GlowForPage(0U).keys[0] == 0x03E0);
    ClearRenderAreaAtmosphere(24U);
    CHECK(present.GlowForPage(0U).keys[0] == 0x021F);
    detail::PresentUbo view{};
    const detail::LightViewQuery query{field, view, 0, false, false};
    std::array<RenderDynamicLight, 3> lights{};
    CHECK(detail::FillViewLights(lights.data(), lights.size(), &query) == 1U);
    CHECK(lights[0].space == LightSpace::World);
    CHECK(lights[0].x == 120.0F);
    CHECK(lights[0].view_z == 4200.0F);
    CHECK(lights[0].position_triplet);
    CHECK(lights[0].radius == 55.0F);
    CHECK(lights[0].color_rgb == 0x4080FFU);
    CHECK(lights[0].intensity == 1.5F);
    field.area_id = 25U;
    page.SetEnvironment(field);
    CHECK(present.GlowForPage(0U).colors[0] == 0x0000FF);
    CHECK(present.GlowForPage(0U).keys[0] == 0x7C00);
    CHECK(detail::FillViewLights(lights.data(), lights.size(), &query) == 1U);
    CHECK(lights[0].color_rgb == 0xFFFFFFU);
    CHECK(lights[0].intensity == 0.6F);
    CHECK(MergeLightingDocument("025", "schema=1\n[[lights]]\nid='torch'\nenabled=false", pack));
    SetPackRenderOverrides(pack);
    CHECK(detail::FillViewLights(lights.data(), lights.size(), &query) == 0U);
    field.area_id = 24U;
    CHECK(detail::FillViewLights(lights.data(), lights.size(), &query) == 1U);
    CHECK(lights[0].intensity == 1.5F);

    std::array<RenderVRAMLightRule, 3> rules{};
    (void)AddRenderVRAMLightRule({.page = 11U, .gain = 2.0F});
    CHECK(FillEffectiveVRAMLightRules(rules.data(), rules.size(), 24U) == 3U);
    CHECK(rules[0].gain == 2.0F);
    CHECK(rules[1].gain == 0.0F);
    CHECK(rules[2].gain == 0.25F);
    ClearRenderModOverrides();
    CHECK(FillEffectiveVRAMLightRules(rules.data(), rules.size(), 25U) == 1U);
    CHECK(rules[0].gain == 0.25F);
    SetPackRenderOverrides({});
    CHECK(present.GlowForPage(0U).colors == present.user_glow.colors);
    page.SetEnvironment(previous);
}

TEST_CASE("render lighting projects signed field anchors through the displayed GTE camera")
{
    using namespace platform::gfx;
    using namespace platform::gfx::detail;
    auto& present = ActiveGPU().present;
    auto& page = present.pages[1];
    const auto previous = page;
    const auto details = present.light_controls.diorama_details;
    const auto restore = core::memory::MakeScopeExit(
        [&]
        {
            SetPackRenderOverrides({});
            page = previous;
            present.light_controls.diorama_details = details;
            ResetLocalLightTracker();
        });
    RenderOverrides pack;
    CHECK(MergeLightingDocument("global", "schema=1\n[[lights]]\nid='lamp'\nspace='world'", pack));
    CHECK(MergeLightingDocument("049", R"(
schema = 1
[[lights]]
id = "lamp"
position = [2176, 2048, -100]
)",
                                pack));
    SetPackRenderOverrides(pack);
    present.light_controls.diorama_details = true;
    page.projection_valid = true;
    page.projection_cx = 150.0F;
    page.projection_cy = 111.0F;
    page.projection_focal = 1000.0F;
    FieldEnvironment field{};
    field.area_id = 49;
    field.cam_x = 23.0F;
    field.cam_y = 33.0F;
    // Q12 yaw of 45 degrees and GTE translation (0, -2896, 4100).
    constexpr float k = 2896.0F / 4096.0F;
    field.camera = {
        .world_from_view = {{k, k, 0, k * 2896}, {-k, k, 0, k * 2896}, {0, 0, 1, -4100}},
        .focus_depth = 4500.0F,
        .water_level = {},
        .water_tolerance = {},
        .world_scale = {},
        .air_basis = {}};
    const float margin = static_cast<float>((WideLogicalWidth() - 320) / 2);
    LightView view{.ubo = {.tex_w = margin + 6, .tex_h = 244, .dst_w = 320, .dst_h = 232}};
    CHECK(PrepareLightEmitters(view, field, false, true));
    CHECK(view.lights.pos_radius[0][0] == doctest::Approx(166.625F));
    CHECK(view.lights.pos_radius[0][1] == doctest::Approx(129.625F));
    CHECK(view.lights.color_pad[0][3] == 4000.0F);
    view.interpolated = true;
    view.sample = {800.0F, 160.0F, 120.0F, {0.0, -2896.5, 4100.0}};
    CHECK(PrepareLightEmitters(view, field, false, true));
    CHECK(view.lights.pos_radius[0][0] == doctest::Approx(172.1F));
    CHECK(view.lights.pos_radius[0][1] == doctest::Approx(134.0F));
    view.interpolated = false;
    field.region = SceneBattle;
    CHECK_FALSE(PrepareLightEmitters(view, field, false, true));
    field.region = SceneWater;
    field.light_atlas = SceneAtlasFishing;
    CHECK_FALSE(PrepareLightEmitters(view, field, false, true));
    field.light_atlas = SceneAtlasCommon;
    field.camera.world_from_view[2][3] = -600.0F;
    CHECK_FALSE(PrepareLightEmitters(view, field, false, true));
    field.camera = {};
    CHECK_FALSE(PrepareLightEmitters(view, field, false, true));
    CHECK(
        MergeLightingDocument("049", "schema=1\n[[lights]]\nid='lamp'\nposition=[123, 133]", pack));
    SetPackRenderOverrides(pack);
    CHECK(PrepareLightEmitters(view, field, false, true));
    CHECK(view.lights.pos_radius[0][0] == 94.0F);
    CHECK(view.lights.pos_radius[0][1] == 96.0F);
}

TEST_CASE("render lighting rejects invalid layers atomically and resets only their scope")
{
    using namespace platform::gfx;
    RenderOverrides pack;
    CHECK(MergeLightingDocument("024", R"(
schema = 1
[atmosphere]
region = "mine"
[[lights]]
id = "lamp"
radius = 62
)",
                                pack));
    constexpr std::string_view kSchema = "schema = 1\n";
    CHECK_FALSE(MergeLightingDocument("area_65536", kSchema, pack));
    CHECK_FALSE(MergeLightingDocument("area_024/", kSchema, pack));
    CHECK_FALSE(MergeLightingDocument("area_024", "schema = 2", pack));
    for (const auto text : {
             "schema = '1'",
             "[atmosphere]\nweather = 1",
             "schema=1\nid='areas/025'",
             "schema=1\ninherit='false'",
             "schema=1\n[atmosphere]\nshadow_strenght=1.5",
             "schema=1\n[atmosphere]\nkey_color=[1, 2, 0]",
             "schema=1\n[atmosphere]\nweather='typhoon'",
             "schema=1\n[atmosphere]\ntime_of_day=-1",
             "schema=1\n[atmosphere]\nday_phase=-0.5",
             "schema=1\n[[lights]]\nid='lamp'\nintensity=nan",
             "schema=1\n[[lights]]\nid=0",
             "schema=1\n[[lights]]\nid='lamp'\nposition=[0, false]",
             "schema=1\n[[lights]]\nid='lamp'\nspace='screen'\nposition=[0, 0, -1]",
             "schema=1\n[[lights]]\nid='lamp'\n[[lights]]\nid='lamp'",
             ("schema=1\n[atmosphere]\nregion='outdoor'\n[[lights]]\nid='new'\n"
              "[[vram_rules]]\npage=512"),
         })
    {
        CAPTURE(text);
        CHECK_FALSE(MergeLightingDocument("area_024", text, pack));
    }
    CHECK(pack.area_atmosphere.size() == 1U);
    CHECK(pack.area_lights.size() == 1U);
    CHECK(pack.light_names.size() == 1U);
    SetPackRenderOverrides(pack);
    CHECK(ResolveAtmosphereForArea(24U).region == SceneMine);
    FieldEnvironment field{};
    field.area_id = 24U;
    detail::PresentUbo view{};
    const detail::LightViewQuery query{field, view, 0, false, false};
    std::array<RenderDynamicLight, 2> lights{};
    CHECK(detail::FillViewLights(lights.data(), lights.size(), &query) == 1U);
    CHECK(lights[0].radius == 62.0F);
    SetPackRenderOverrides({});
    CHECK(MergeLightingDocument("global", "schema=1\n[atmosphere]\nfog_density=0.25", pack));
    CHECK(MergeLightingDocument("area_24", "schema=1\ninherit=false", pack));
    CHECK(pack.area_atmosphere.empty());
    CHECK(pack.area_lights.empty());
    CHECK(pack.global_atmosphere.fog_density == 0.25F);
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
