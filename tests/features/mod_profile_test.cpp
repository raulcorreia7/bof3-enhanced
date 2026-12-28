#include "../test_util.h"
#include "engine/modding/mod_profile.h"
#include "engine/platform/video/video.h"
#include "engine/settings/options.h"

#include <array>
#include <doctest.h>
#include <filesystem>
#include <string_view>

namespace
{
constexpr std::string_view kHd = R"(schema_version = 1
[display.resolution]
internal_res = 4
aspect = "fit"
widescreen = "16_9"
[display.filters]
output_filter = "pixel_art_aa"
post_aa = "smaa"
display_effect = "selective_glow"
[display.rendering]
texture_filter = "sharp_bilinear"
texture_policy = "polys_only"
texture_scale = "2x"
[display.color]
color_24bit = true
chroma_smooth = true
dither = "deband"
[display]
vsync = "auto"
[audio.output]
low_pass = true
character = "clear"
)";
constexpr unsigned kHdScale = 4U;

TEST_CASE("mod_profile: save and restore overrides")
{
    const auto folder = test_util::MakeTempDir("bof3-mod-profile");
    const auto file = folder / "base.toml";
    runtime::Settings settings;
    CHECK(runtime::SaveSettings(file, settings));
    runtime::LaunchOverrides overrides{settings, settings};
    settings.internal_res = 2U;
    overrides.launch = settings;
    modding::ModProfile profile;
    CHECK_FALSE(profile.Enabled());
    CHECK(profile.Enable(kHd, settings, overrides));
    CHECK(profile.Enabled());
    CHECK(settings.internal_res == kHdScale);
    CHECK(settings.chroma_smooth);
    CHECK(settings.texture_scale == 2);
    CHECK(settings.audio_low_pass);
    CHECK(settings.audio_character == 2);

    // A user changes one overridden field and an unrelated field while the profile is active.
    settings.texture_scale = static_cast<int>(kHdScale);
    settings.mute_on_focus_loss = true;
    CHECK(runtime::SaveSettings(file, settings, &overrides));
    const auto saved = runtime::ReadSettings(file);
    CHECK(saved.internal_res == runtime::Settings{}.internal_res);
    CHECK(saved.chroma_smooth == runtime::Settings{}.chroma_smooth);
    CHECK(saved.display_effect == 0);
    CHECK_FALSE(saved.audio_low_pass);
    CHECK(saved.audio_character == 0);
    CHECK(saved.texture_scale == settings.texture_scale);
    CHECK(saved.mute_on_focus_loss);
    profile.Disable(settings, overrides);
    profile.Disable(settings, overrides);
    CHECK_FALSE(profile.Enabled());
    CHECK(settings.internal_res == 2U);
    CHECK(overrides.launch.internal_res == 2U);
    CHECK(settings.texture_scale == saved.texture_scale);
    CHECK(settings.mute_on_focus_loss);
    CHECK(settings.chroma_smooth == runtime::Settings{}.chroma_smooth);
    CHECK_FALSE(settings.audio_low_pass);
    CHECK(settings.audio_character == 0);
    CHECK(overrides.file.internal_res == runtime::Settings{}.internal_res);
    std::filesystem::remove_all(folder);
}

constexpr auto kBad = std::to_array<std::string_view>({
    "",
    "schema_version = 2\n[display.resolution]\ninternal_res = 2",
    "[video]\ninternal_res = 2",
    "schema_version = 1\n[display.unknown]\nfoo = 1",
    "schema_version = 1\n[display.resolution]\ninternal_res = 9",
    "schema_version = 1\n[display.resolution]\ninternal_res = \"2\"",
    "schema_version = 1\n[disc]\npath = \"game.cue\"",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = [0x1000000]",
});

TEST_CASE("mod_profile: rejects invalid profiles")
{
    runtime::Settings settings;
    runtime::LaunchOverrides overrides{};
    modding::ModProfile profile;
    CHECK(profile.Enable(kHd, settings, overrides));
    for (const auto text : kBad)
    {
        CHECK_FALSE(profile.Enable(text, settings, overrides));
        CHECK(profile.Enabled());
        CHECK(settings.internal_res == kHdScale);
        CHECK(overrides.launch.internal_res == kHdScale);
        CHECK(settings.audio_low_pass);
        CHECK(overrides.launch.audio_character == 2);
    }
    profile.Disable(settings, overrides);
    CHECK(settings.internal_res == runtime::Settings{}.internal_res);
    CHECK(overrides.launch.internal_res == runtime::Settings{}.internal_res);
}
}
