#include "../test_util.h"
#include "engine/settings/options.h"
#include "features/mods/mod_profile.h"
#include "platform/video/video.h"

#include <array>
#include <doctest.h>
#include <filesystem>
#include <string_view>

namespace
{
constexpr std::string_view kHd = R"(schema_version = 1
[display.resolution]
internal_res = 4
aspect = "display"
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

TEST_CASE("mod_profile: saved edit restores launch value")
{
    const auto folder = test_util::MakeTempDir("bof3-mod-profile");
    const auto file = folder / "edit.toml";
    runtime::Settings settings;
    runtime::LaunchOverrides overrides{};
    settings.internal_res = 2U;
    modding::ModProfile profile;
    CHECK(runtime::SaveSettings(file, settings, &overrides));
    CHECK(profile.Enable("schema_version = 1\n[display.resolution]\ninternal_res = 1\n", settings,
                         overrides));
    CHECK(runtime::SaveSettings(file, settings, &overrides));
    profile.Disable(settings, overrides);
    CHECK(runtime::ReadSettings(file).internal_res == 2U);
    CHECK(settings.internal_res == 2U);
    CHECK(overrides.file.internal_res == runtime::Settings{}.internal_res);
    std::filesystem::remove_all(folder);
}

TEST_CASE("mod_profile: canonical fields")
{
    runtime::Settings settings;
    runtime::LaunchOverrides overrides{settings, settings};
    modding::ModProfile profile;
    constexpr std::string_view kCanonical = R"(schema_version = 1
[display.resolution]
internal_res = 4
[display.rendering]
texture_scale = "2x"
[display.filters]
display_effect = "selective_glow"
[display.atmosphere]
glow_colors = [0xC073FF, 0xFFE593]
[audio.output]
low_pass = true
character = "warm"
)";
    CHECK(profile.Enable(kCanonical, settings, overrides));
    CHECK(profile.Enabled());
    CHECK(settings.internal_res == kHdScale);
    CHECK(settings.texture_scale == 2);
    CHECK(settings.display_effect == static_cast<int>(platform::gfx::DisplayEffect::SelectiveGlow));
    CHECK(settings.glow_colors[0] == 0xC073FF);
    CHECK(settings.glow_colors[1] == 0xFFE593);
    CHECK(settings.audio_low_pass);
    CHECK(settings.audio_character == 1);
    profile.Disable(settings, overrides);
    CHECK_FALSE(profile.Enabled());
    CHECK(settings.internal_res == runtime::Settings{}.internal_res);
    CHECK(settings.texture_scale == runtime::Settings{}.texture_scale);
    CHECK(settings.display_effect == 0);
    CHECK(settings.glow_colors == runtime::Settings{}.glow_colors);
    CHECK_FALSE(settings.audio_low_pass);
    CHECK(settings.audio_character == 0);
}

TEST_CASE("mod_profile: switching profiles")
{
    runtime::Settings settings;
    runtime::LaunchOverrides overrides{};
    modding::ModProfile profile;
    constexpr std::string_view kSwitch = R"(schema_version = 1
[display.resolution]
internal_res = 2
[display]
look_preset = "modern_hd"
)";
    CHECK(profile.Enable(kSwitch, settings, overrides));
    CHECK(settings.internal_res == 2U);
    CHECK(settings.color_24bit);
    settings.internal_res = kHdScale;
    CHECK(profile.Enable("schema_version = 1\n[display.accessibility]\nflash_reduction=true",
                         settings, overrides));
    CHECK(settings.flash_reduction);
    CHECK(settings.color_24bit == runtime::Settings{}.color_24bit);
    CHECK(overrides.launch.color_24bit == runtime::Settings{}.color_24bit);
    profile.Disable(settings, overrides);
    CHECK_FALSE(settings.flash_reduction);
    CHECK(settings.internal_res == kHdScale);
    CHECK(settings.present_shader == runtime::Settings{}.present_shader);
}

TEST_CASE("mod_profile: glow color persistence")
{
    const auto folder = test_util::MakeTempDir("bof3-mod-profile");
    const auto file = folder / "glow.toml";
    CHECK(runtime::UpdateConfigSection(file, "display.atmosphere",
                                       "glow_colors = [0x123456, 0x222222, 0x333333]"));
    constexpr std::array<int, 4> kUser{0x123456, 0x222222, 0x333333, -1};
    constexpr std::array<int, 4> kPack{0xC073FF, 0xFFE593, -1, -1};
    runtime::Settings settings = runtime::ReadSettings(file);
    runtime::LaunchOverrides overrides{settings, settings};
    modding::ModProfile profile;
    constexpr std::string_view kGlow = R"(schema_version = 1
[display.filters]
display_effect = "selective_glow"
[display.atmosphere]
glow_colors = [0xC073FF, 0xFFE593]
)";
    CHECK(profile.Enable(kGlow, settings, overrides));
    CHECK(settings.glow_colors == kPack);
    CHECK(settings.display_effect != 0);
    CHECK(runtime::SaveSettings(file, settings, &overrides));
    const auto saved = runtime::ReadSettings(file);
    CHECK(saved.glow_colors == kUser);
    CHECK(saved.display_effect == 0);
    CHECK(profile.Enable("schema_version = 1\n[display.atmosphere]\nglow_colors = []", settings,
                         overrides));
    CHECK(settings.glow_colors == runtime::Settings{}.glow_colors);
    CHECK(settings.display_effect == 0);
    profile.Disable(settings, overrides);
    CHECK(settings.glow_colors == kUser);
    CHECK(overrides.launch.glow_colors == kUser);
    CHECK(settings.display_effect == 0);
    std::filesystem::remove_all(folder);
}

constexpr auto kBad = std::to_array<std::string_view>({
    "",
    "schema_version = 2\n[display.resolution]\ninternal_res = 2",
    "[video]\ninternal_res = 2",
    "schema_version = 1\n[video]\ninternal_res = 2",
    "schema_version = 1\n[audio]\nlow_pass = true",
    "schema_version = 1\n[glow]\ncolors = [1]",
    "schema_version = 1",
    "schema_version = 1\n[display]",
    "schema_version = 1\n[display.unknown]\nfoo = 1",
    "schema_version = 1\n[[display]]",
    "schema_version = 1\n[display.resolution]\ninternal_res = 9",
    "schema_version = 1\n[display.resolution]\ninternal_res = 2.0",
    "schema_version = 1\n[display.resolution]\ninternal_res = \"2\"",
    "schema_version = 1\n[display.hud]\nhud_opacity = -1",
    "schema_version = 1\n[display.window]\nfullscreen = \"false\"",
    "schema_version = 1\n[display]\nvsync = 1234",
    "schema_version = 1\n[display]\nvsync = \"automatic\"",
    "schema_version = 1\n[display]\nlook_preset = \"faithful\"",
    "schema_version = 1\n[display]\nlook_preset = \"recommended\"",
    "schema_version = 1\n[display.filters]\npost_aa = \"invalid\"",
    "schema_version = 1\n[display.filters]\nfilter = []",
    "schema_version = 1\n[display.rendering]\nmotion_interpolation = true",
    "schema_version = 1\n[display.resolution]\ninternal_res = 1\nfoo = 2",
    "schema_version = 1\n[display.resolution]\ninternal_res = 1\ninternal_res = 2",
    "schema_version = 1\n[display.resolution]\nwidescreen = \"16:9\"",
    "schema_version = 1\n[display.resolution]\ninternal_res = 1\n[saves]\ncard1 = \"other.mcr\"",
    "schema_version = 1\n[disc]\npath = \"game.cue\"",
    "schema_version = 1\n[display]\nfullscreen = true\n[scripts]\nsource = \"test\"",
    "schema_version = 1\n[cheats.battle]\nrng = \"lively\"",
    "schema_version = 1\n[cheats.battle]\nrng = 2",
    "schema_version = 1\n[audio.output]\nlow_pass = 1",
    "schema_version = 1\n[audio.output]\ncharacter = 1",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = [0x1000000]",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = [-1]",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = [false]",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = [1.0]",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = [1, 2, 3, 4, 5]",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = 1",
    "schema_version = 1\n[display.atmosphere]\nglow_colors = [1]\nextra = 2",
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
