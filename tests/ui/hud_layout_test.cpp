#include "ui/screens/hud_layout.h"

#include <cmath>
#include <doctest.h>
#include <limits>
#include <string_view>
#include <type_traits>
#include <utility>

static_assert(std::is_trivially_copyable_v<ui::ResolvedHUDLayout>);
static_assert(noexcept(std::declval<const ui::WidescreenHUDLayout&>().ResolveForAspect(1.0F)));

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
    const auto parsed = ui::WidescreenHUDLayout::ParseTOML(kValidLayoutTOML);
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
    const auto def = ui::WidescreenHUDLayout::MakeDefault();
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
        CHECK(resolved.aspect == doctest::Approx(ui::kReferenceAspect4x3));
        CHECK(resolved.content_scale_x == doctest::Approx(1.0F));
    }
}

TEST_CASE("hud_layout: rejects invalid TOML manifests")
{
    CHECK_FALSE(ui::WidescreenHUDLayout::ParseTOML("").has_value());
    CHECK_FALSE(ui::WidescreenHUDLayout::ParseTOML("schema = 2\n").has_value());
    CHECK_FALSE(ui::WidescreenHUDLayout::ParseTOML("schema = 1\nunknown = true\n").has_value());
    CHECK_FALSE(ui::WidescreenHUDLayout::ParseTOML("schema = 1\n[defaults]\nsafe_inset_x = 0.9\n")
                    .has_value());
    CHECK_FALSE(
        ui::WidescreenHUDLayout::ParseTOML("schema = 1\n[profiles.bad]\ndialog_max_width = 0.5\n")
            .has_value());
    CHECK_FALSE(
        ui::WidescreenHUDLayout::ParseTOML("schema = 1\n[profiles.\"16:9\"]\naspect = -1.0\n")
            .has_value());
    CHECK_FALSE(ui::WidescreenHUDLayout::ParseTOML(
                    "schema = 1\n[profiles.a]\naspect = 1.77\n[profiles.b]\naspect = 1.77\n")
                    .has_value());
}

TEST_CASE("hud_layout: ApplyWidescreenHUDLayout updates and clears global active layout")
{
    CHECK(runtime::ValidateWidescreenHUDLayout(kValidLayoutTOML));
    CHECK(runtime::ApplyWidescreenHUDLayout(kValidLayoutTOML));
    const auto active = ui::ActiveWidescreenHUDLayout();
    CHECK(active != nullptr);
    if (active != nullptr)
    {
        CHECK(active->ResolveForAspect(16.0F / 9.0F).dialog_max_width == doctest::Approx(0.70F));
    }

    CHECK_FALSE(runtime::ApplyWidescreenHUDLayout("schema = 2\n"));
    CHECK(ui::ActiveWidescreenHUDLayout() != nullptr);

    CHECK(runtime::ApplyWidescreenHUDLayout({}));
    CHECK(ui::ActiveWidescreenHUDLayout() == nullptr);
}
} // namespace
