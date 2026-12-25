#include "engine/hud_layout.h"
#include "engine/media/brightmap_rules.h"
#include "runtime/ui_skin.h"
#include "ui/screens/widescreen_gap.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/skin_atlas.h"
#include "ui/toolkit/theme.h"

#include <cmath>
#include <doctest.h>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

static_assert(std::is_trivially_copyable_v<runtime::ResolvedHUDLayout>);
static_assert(noexcept(std::declval<const runtime::WidescreenHUDLayout&>().ResolveForAspect(1.0F)));

namespace
{
constexpr std::string_view kValidLayoutTOML = R"(
schema = 1

[defaults]
safe_inset_x = 0.02
safe_inset_y = 0.025
battle_anchor_margin_x = 0.03
battle_anchor_margin_y = 0.035
dialog_max_width = 0.80
dialog_bottom_margin = 0.04
menu_frame_width = 0.82
menu_frame_height = 0.82
title_frame_width = 0.72
save_frame_width = 0.78

[profiles."4:3"]
dialog_max_width = 0.90
battle_anchor_margin_x = 0.02

[profiles."16:9"]
dialog_max_width = 0.70
battle_anchor_margin_x = 0.04

[profiles."21:9"]
dialog_max_width = 0.56
battle_anchor_margin_x = 0.06

[profiles."32:9"]
dialog_max_width = 0.42
battle_anchor_margin_x = 0.09

[profiles."5:2"]
aspect = 2.5
dialog_max_width = 0.52
)";

TEST_CASE("hud_layout: parse valid schema 1 TOML and resolve across aspects")
{
    const auto parsed = runtime::WidescreenHUDLayout::ParseTOML(kValidLayoutTOML);
    CHECK(parsed.has_value());
    if (!parsed)
    {
        return;
    }
    CHECK_FALSE(parsed->Empty());
    CHECK(parsed->Profiles().size() == 5U);

    const auto r43 = parsed->ResolveForAspect(4.0F / 3.0F);
    CHECK(r43.dialog_max_width == doctest::Approx(0.90F));
    CHECK(r43.content_scale_x == doctest::Approx(1.0F));
    CHECK(r43.battle_anchor_margin_x == doctest::Approx(0.02F));

    const auto r169 = parsed->ResolveForAspect(16.0F / 9.0F);
    CHECK(r169.dialog_max_width == doctest::Approx(0.70F));
    CHECK(r169.content_scale_x == doctest::Approx((16.0F / 9.0F) / (4.0F / 3.0F)));
    CHECK(r169.battle_anchor_margin_x == doctest::Approx(0.04F));

    const auto r219 = parsed->ResolveForAspect(21.0F / 9.0F);
    CHECK(r219.dialog_max_width == doctest::Approx(0.56F));
    CHECK(r219.battle_anchor_margin_x == doctest::Approx(0.06F));

    const auto r329 = parsed->ResolveForAspect(32.0F / 9.0F);
    CHECK(r329.dialog_max_width == doctest::Approx(0.42F));
    CHECK(r329.battle_anchor_margin_x == doctest::Approx(0.09F));

    // Midpoint interpolation between 16:9 and 21:9 stays strictly monotonic.
    const auto rmid = parsed->ResolveForAspect(2.0F);
    CHECK(rmid.dialog_max_width < r169.dialog_max_width);
    CHECK(rmid.dialog_max_width > r219.dialog_max_width);
    CHECK(rmid.battle_anchor_margin_x > r169.battle_anchor_margin_x);
    CHECK(rmid.battle_anchor_margin_x < r219.battle_anchor_margin_x);

    // Narrow portrait preserves true aspect and clamps margins to the narrowest profile.
    const auto r916 = parsed->ResolveForAspect(9.0F / 16.0F);
    CHECK(r916.aspect == doctest::Approx(9.0F / 16.0F));
    CHECK(r916.content_scale_x == doctest::Approx(1.0F));
    CHECK(r916.dialog_max_width == doctest::Approx(0.90F));

    // Ultrawide beyond 32:9 preserves true Hor+ aspect and scale without artificial clamping.
    const auto r489 = parsed->ResolveForAspect(48.0F / 9.0F);
    CHECK(r489.aspect == doctest::Approx(48.0F / 9.0F));
    CHECK(r489.content_scale_x == doctest::Approx(4.0F));
    CHECK(r489.dialog_max_width == doctest::Approx(0.42F));
}

TEST_CASE("hud_layout: default profiles and invalid aspect fallback")
{
    const auto def = runtime::WidescreenHUDLayout::MakeDefault();
    CHECK(def.Profiles().size() == 6U);

    const float bad_values[] = {
        0.0F,
        -1.5F,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
    };
    for (const float bad : bad_values)
    {
        const auto resolved = def.ResolveForAspect(bad);
        CHECK(std::isfinite(resolved.aspect));
        CHECK(resolved.aspect == doctest::Approx(runtime::kReferenceAspect4x3));
        CHECK(resolved.content_scale_x == doctest::Approx(1.0F));
    }
}

TEST_CASE("hud_layout: rejects invalid TOML manifests")
{
    CHECK_FALSE(runtime::WidescreenHUDLayout::ParseTOML("").has_value());
    CHECK_FALSE(runtime::WidescreenHUDLayout::ParseTOML("schema = 2\n").has_value());
    CHECK_FALSE(
        runtime::WidescreenHUDLayout::ParseTOML("schema = 1\nunknown = true\n").has_value());
    CHECK_FALSE(
        runtime::WidescreenHUDLayout::ParseTOML("schema = 1\n[defaults]\nsafe_inset_x = 0.9\n")
            .has_value());
    CHECK_FALSE(runtime::WidescreenHUDLayout::ParseTOML(
                    "schema = 1\n[profiles.bad]\ndialog_max_width = 0.5\n")
                    .has_value());
    CHECK_FALSE(
        runtime::WidescreenHUDLayout::ParseTOML("schema = 1\n[profiles.\"16:9\"]\naspect = -1.0\n")
            .has_value());
    CHECK_FALSE(runtime::WidescreenHUDLayout::ParseTOML(
                    "schema = 1\n[profiles.a]\naspect = 1.77\n[profiles.b]\naspect = 1.77\n")
                    .has_value());
}

TEST_CASE("hud_layout: ApplyWidescreenHUDLayout updates and clears global active layout")
{
    CHECK(runtime::ValidateWidescreenHUDLayout(kValidLayoutTOML));
    CHECK(runtime::ApplyWidescreenHUDLayout(kValidLayoutTOML));
    const auto active = runtime::ActiveWidescreenHUDLayout();
    CHECK(active != nullptr);
    if (active != nullptr)
    {
        CHECK(active->ResolveForAspect(16.0F / 9.0F).dialog_max_width == doctest::Approx(0.70F));
    }

    CHECK_FALSE(runtime::ApplyWidescreenHUDLayout("schema = 2\n"));
    CHECK(runtime::ActiveWidescreenHUDLayout() != nullptr);

    CHECK(runtime::ApplyWidescreenHUDLayout({}));
    CHECK(runtime::ActiveWidescreenHUDLayout() == nullptr);
}

TEST_CASE("brightmap_rules: parses schema=1 manifest, rejects neutral UI, clamps spectral gain")
{
    constexpr std::string_view kManifest = R"(
schema = 1
name = "Brightmaps Rules"
mapping = "mapping.toml"

[protection]
alpha_cutoff = 64
ui_flat_white_luma = 0.85
ui_flat_white_max_sat = 0.14
hdr_gain_min = 0.0
hdr_gain_max = 4.0
default_hdr_gain = 1.0
excluded_keywords = ["ui", "font", "textbox"]

[[rule_files]]
id = "flames"
file = "rules/flames.toml"
)";
    constexpr std::string_view kRuleFile = R"(
schema = 1
id = "flames"

[[rules]]
id = "warm-flame"
hue_ranges = [[0.0, 58.0], [345.0, 360.0]]
min_saturation = 0.36
min_luma = 0.34
min_alpha = 64
gain = 2.50
softness = 0.35
auto_spectral = true
)";
    const std::map<std::string, std::string> rules{{"rules/flames.toml", std::string(kRuleFile)}};
    CHECK(runtime::ValidateBrightmapRules(kManifest, rules, "schema = 1\n"));
    CHECK_FALSE(runtime::ValidateBrightmapRules("schema = 2\n", rules));
    CHECK_FALSE(runtime::ValidateBrightmapRules(kManifest, rules, "invalid = ["));

    CHECK(runtime::ApplyBrightmapRules(kManifest, rules, "schema = 1\n"));
    const auto active = runtime::ActiveBrightmapRules();
    CHECK(active != nullptr);
    if (active == nullptr)
    {
        return;
    }
    CHECK(active->rules.size() == 1U);
    CHECK(runtime::HasSpectralBrightmapRules());
    CHECK(runtime::IsSpectralTextureExcluded("ui_dialog_panel"));
    CHECK_FALSE(runtime::IsSpectralTextureExcluded("campfire_flame_01"));

    // Neutral flat white UI pixel is strictly rejected.
    CHECK(runtime::EvaluateSpectralBrightmap(*active, 250U, 250U, 250U, 255U) == 0.0F);
    // Low alpha pixel below cutoff is strictly rejected.
    CHECK(runtime::EvaluateSpectralBrightmap(*active, 255U, 140U, 20U, 32U) == 0.0F);
    // Saturated warm flame pixel lights up, clamped to the subtle ceiling (<= 1.5).
    const float flame_gain = runtime::EvaluateSpectralBrightmap(*active, 255U, 140U, 20U, 255U);
    CHECK(flame_gain > 0.0F);
    CHECK(flame_gain <= 1.5F);
    // Cool gray pixel fails hue/saturation thresholds.
    CHECK(runtime::EvaluateSpectralBrightmap(*active, 100U, 105U, 110U, 255U) == 0.0F);

    CHECK(runtime::ApplyBrightmapRules({}));
    CHECK(runtime::ActiveBrightmapRules() == nullptr);
    CHECK_FALSE(runtime::HasSpectralBrightmapRules());
}

TEST_CASE("widescreen_gap: DrawWidescreenGapFrame stays strictly outside frame.game")
{
    auto backend = std::make_unique<ui::Backend>();
    const bool ready = backend->InitHeadless();
    CHECK(ready);
    if (!ready)
    {
        return;
    }
    backend->BeginFrame({1280.0F, 720.0F});
    const ui::UIFrame frame =
        ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {160.0F, 0.0F, 1120.0F, 720.0F});
    ui::Probe probe;
    const ui::Canvas canvas(backend.get(), frame, &probe);
    const ui::UITheme theme = ui::MakeNeutralTheme();
    ui::DrawWidescreenGapFrame(canvas, frame, theme, nullptr, 1.0F);
    const ui::DrawFrameData draw = backend->CaptureDrawData();
    CHECK_FALSE(draw.vertices.empty());
    for (const ui::DrawVertex& v : draw.vertices)
    {
        const bool outside_game = (v.x <= frame.game.x0) || (v.x >= frame.game.x1);
        CHECK(outside_game);
    }
    CHECK(probe.items.size() == 2U);
    for (const auto& item : probe.items)
    {
        if (item.name != "widescreen_gap")
        {
            continue;
        }
        const bool strictly_left = item.rect.x1 <= frame.game.x0;
        const bool strictly_right = item.rect.x0 >= frame.game.x1;
        CHECK((strictly_left || strictly_right));
    }

    backend->BeginFrame({1280.0F, 720.0F});
    const ui::UIFrame full = ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 1280.0F, 720.0F});
    ui::Probe no_gap_probe;
    const ui::Canvas full_canvas(backend.get(), full, &no_gap_probe);
    ui::DrawWidescreenGapFrame(full_canvas, full, theme, nullptr, 1.0F);
    CHECK(no_gap_probe.items.empty());
    CHECK(backend->CaptureDrawData().vertices.empty());

    runtime::BakedUISkin baked;
    baked.width = 64;
    baked.height = 64;
    baked.source_hash = 1ULL;
    baked.rgba.assign(64UZ * 64UZ * 4UZ, 255U);
    baked.panel_tile = {0.0F, 0.0F, 0.25F, 0.25F, 16, 16};
    baked.panel_tiles.fill(baked.panel_tile);
    baked.frame = {0.0F,   0.0F,   0.625F, 0.625F, 0.25F, 0.25F,
                   0.375F, 0.375F, 16.0F,  16.0F,  16.0F, 16.0F};
    ui::SkinAtlas skin;
    CHECK(skin.LoadFromBaked(backend.get(), baked));
    const ui::UITheme skin_theme = ui::MakeGameTheme(&skin, true, 0.0F);
    CHECK(skin_theme.panel_tile_tex != ui::kInvalidTexture);

    backend->BeginFrame({3440.0F, 1440.0F});
    const ui::UIFrame ultra =
        ui::MakeFrame({3440.0F, 1440.0F}, 1.0F, {760.0F, 0.0F, 2680.0F, 1440.0F});
    ui::DrawWidescreenGapFrame(ui::Canvas(backend.get(), ultra), ultra, skin_theme, nullptr, 1.0F);
    const ui::DrawFrameData tiled = backend->CaptureDrawData();
    CHECK(tiled.vertices.size() == 16U);
    CHECK(tiled.indices.size() == 24U);
    for (const ui::DrawVertex& v : tiled.vertices)
    {
        CHECK(((v.x <= ultra.game.x0) || (v.x >= ultra.game.x1)));
    }
    int repeated_quads = 0;
    for (const ui::DrawCommand& cmd : tiled.cmds)
    {
        if (cmd.texture_index <= 0)
        {
            continue;
        }
        repeated_quads += static_cast<int>(cmd.elem_count / 6U);
        const ui::DrawVertex& v_max = tiled.vertices[tiled.indices[cmd.idx_offset + 2U]];
        CHECK(std::fabs(v_max.u - (760.0F / 16.0F)) < 1e-3F);
        CHECK(std::fabs(v_max.v - (1440.0F / 16.0F)) < 1e-3F);
    }
    CHECK(repeated_quads == 2);

    ui::UITheme fallback_theme = skin_theme;
    fallback_theme.panel_tile_tex = ui::kInvalidTexture;
    backend->BeginFrame({3440.0F, 1440.0F});
    ui::DrawWidescreenGapFrame(ui::Canvas(backend.get(), ultra), ultra, fallback_theme, nullptr,
                               1.0F);
    CHECK(backend->CaptureDrawData().indices.size() / 6U > 4U);

    skin.Release(backend.get());
    backend->Shutdown();
}
} // namespace
