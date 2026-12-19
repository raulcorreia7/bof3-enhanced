#include "../test_util.h"
#include "engine/settings/options.h"
#include "features/mods/mod_profile.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <string_view>

namespace
{
constexpr std::string_view kHd = R"([video]
internal_res = 4
aspect = "display"
widescreen = "16_9"
present_shader = "pixel_art_aa"
tex_3d_filter = "sharp_bilinear"
texture_policy = "polys_only"
texture_scale = "2x"
texture_scale_algo = "xbrz"
post_aa = "smaa"
color_24bit = true
chroma_smooth = true
dither = "deband"
display_effect = "selective_glow"
vsync = "auto"
[audio]
low_pass = true
character = "clear"
)";
constexpr unsigned kHdScale = 4U;

bool CheckSaving(const std::filesystem::path& file)
{
    engine::Settings settings;
    if (!engine::SaveSettings(file, settings))
    {
        return false;
    }
    engine::LaunchOverrides overrides{settings, settings};
    settings.internal_res = 2U;
    overrides.launch = settings;
    engine::ModProfile profile;
    if (profile.Enabled() || !profile.Enable(kHd, settings, overrides) || !profile.Enabled() ||
        settings.internal_res != kHdScale || !settings.chroma_smooth ||
        settings.texture_scale != 2 || !settings.audio_low_pass || settings.audio_character != 2)
    {
        return false;
    }

    // A user changes one overridden field and an unrelated field while the profile is active.
    settings.texture_scale = static_cast<int>(kHdScale);
    settings.mute_on_focus_loss = true;
    if (!engine::SaveSettings(file, settings, &overrides))
    {
        return false;
    }
    const auto saved = engine::ReadSettings(file);
    if (saved.internal_res != engine::Settings{}.internal_res || saved.chroma_smooth ||
        saved.display_effect != 0 || saved.audio_low_pass || saved.audio_character != 0 ||
        saved.texture_scale != settings.texture_scale || !saved.mute_on_focus_loss)
    {
        return false;
    }
    profile.Disable(settings, overrides);
    profile.Disable(settings, overrides);
    return !profile.Enabled() && settings.internal_res == 2U &&
           overrides.launch.internal_res == 2U && settings.texture_scale == saved.texture_scale &&
           settings.mute_on_focus_loss && !settings.chroma_smooth && !settings.audio_low_pass &&
           settings.audio_character == 0 &&
           overrides.file.internal_res == engine::Settings{}.internal_res;
}

bool CheckSavedEdit(const std::filesystem::path& file)
{
    engine::Settings settings;
    engine::LaunchOverrides overrides{};
    settings.internal_res = 2U;
    engine::ModProfile profile;
    if (!engine::SaveSettings(file, settings, &overrides) ||
        !profile.Enable("[video]\ninternal_res=1", settings, overrides) ||
        !engine::SaveSettings(file, settings, &overrides))
    {
        return false;
    }
    profile.Disable(settings, overrides);
    return engine::ReadSettings(file).internal_res == 2U && settings.internal_res == 2U &&
           overrides.file.internal_res == engine::Settings{}.internal_res;
}

bool CheckCanonicalProfile()
{
    engine::Settings settings;
    engine::LaunchOverrides overrides{settings, settings};
    engine::ModProfile profile;
    constexpr std::string_view kCanonical = R"(schema_version = 2
[display.resolution]
internal_res = 4
[display.rendering]
texture_scale = 2
[display.filters]
display_effect = "selective_glow"
[display.atmosphere]
glow_colors = [0xC073FF, 0xFFE593]
[audio.output]
low_pass = true
character = "warm"
)";
    if (!profile.Enable(kCanonical, settings, overrides) || !profile.Enabled() ||
        settings.internal_res != kHdScale || settings.texture_scale != 2 ||
        settings.display_effect != static_cast<int>(frontend::DisplayEffect::SelectiveGlow) ||
        settings.glow_colors[0] != 0xC073FF || settings.glow_colors[1] != 0xFFE593 ||
        !settings.audio_low_pass || settings.audio_character != 1)
    {
        return false;
    }
    profile.Disable(settings, overrides);
    return !profile.Enabled() && settings.internal_res == engine::Settings{}.internal_res &&
           settings.texture_scale == 0 && settings.display_effect == 0 &&
           settings.glow_colors == engine::Settings{}.glow_colors && !settings.audio_low_pass &&
           settings.audio_character == 0;
}

bool CheckSwitch()
{
    engine::Settings settings;
    engine::LaunchOverrides overrides{};
    engine::ModProfile profile;
    if (!profile.Enable("[video]\ninternal_res=2\nlook_preset='modern_hd'", settings, overrides) ||
        settings.internal_res != 2U || !settings.color_24bit)
    {
        return false;
    }
    settings.internal_res = kHdScale;
    if (!profile.Enable("[video]\nflash_reduction=true", settings, overrides) ||
        !settings.flash_reduction || settings.color_24bit || overrides.launch.color_24bit)
    {
        return false;
    }
    profile.Disable(settings, overrides);
    return !settings.flash_reduction && settings.internal_res == kHdScale &&
           settings.present_shader == engine::Settings{}.present_shader;
}

bool CheckGlow(const std::filesystem::path& file)
{
    if (!engine::UpdateConfigSection(file, "glow", "colors = [0x123456, 0x222222, 0x333333]"))
    {
        return false;
    }
    constexpr std::array<int, 4> kUser{0x123456, 0x222222, 0x333333, -1};
    constexpr std::array<int, 4> kPack{0xC073FF, 0xFFE593, -1, -1};
    engine::Settings settings = engine::ReadSettings(file);
    engine::LaunchOverrides overrides{settings, settings};
    engine::ModProfile profile;
    if (!profile.Enable(R"([video]
display_effect = "selective_glow"
[glow]
colors = [0xC073FF, 0xFFE593]
)",
                        settings, overrides) ||
        settings.glow_colors != kPack || settings.display_effect == 0 ||
        !engine::SaveSettings(file, settings, &overrides))
    {
        return false;
    }
    const auto saved = engine::ReadSettings(file);
    if (saved.glow_colors != kUser || saved.display_effect != 0 ||
        !profile.Enable("[glow]\ncolors = []", settings, overrides) ||
        settings.glow_colors != engine::Settings{}.glow_colors || settings.display_effect != 0)
    {
        return false;
    }
    profile.Disable(settings, overrides);
    return settings.glow_colors == kUser && overrides.launch.glow_colors == kUser &&
           settings.display_effect == 0;
}

constexpr auto kBad = std::to_array<std::string_view>({
    "",
    "[audio]",
    "[audio]\nlow_pass=1",
    "[audio]\ncharacter='loud'",
    "[audio]\ncharacter=1",
    "[audio]\ncharacter='warm'\nmuted=1",
    "[audio]\nvolume=1.0",
    "[video]\nlow_pass=true",
    "[video]",
    "[video",
    "[[video]]",
    "[video]\nx=1",
    "[video]\ninternal_res=9",
    "[video]\nhud_opacity=-1",
    "[video]\nfullscreen='false'",
    "[video]\ninternal_res=2.0",
    "[video]\nvsync=1234",
    "[video]\npost_aa='invalid'",
    "[video]\nfilter=[]",
    "[video]\ninternal_res=1\nfoo=2",
    "[video]\ninternal_res=1\ninternal_res=2",
    "[video]\ninternal_res=1\n[saves]\ncard1='other.mcr'",
    "[disc]\npath='game.cue'",
    "[video]\nfullscreen=true\n[scripts]\nsource='test'",
    "[video.files]\nentry='path'",
    "[glow]",
    "[glow]\ncolor=1",
    "[glow]\ncolors=[-1]",
    "[glow]\ncolors=[0x1000000]",
    "[glow]\ncolors=[1, 2, 3, 4, 5]",
    "[glow]\ncolors=[false]",
    "[glow]\ncolors=[1.0]",
    "[glow]\ncolors=[1]\nextra=2",
    "[display.resolution]\ninternal_res=9",
    "[display.unknown]\nfoo=1",
    "[display.atmosphere]\nglow_colors=[0x1000000]",
});

bool CheckRejection()
{
    engine::Settings settings;
    engine::LaunchOverrides overrides{};
    engine::ModProfile profile;
    if (!profile.Enable(kHd, settings, overrides))
    {
        return false;
    }
    for (const auto text : kBad)
    {
        if (profile.Enable(text, settings, overrides) || !profile.Enabled() ||
            settings.internal_res != kHdScale || overrides.launch.internal_res != kHdScale ||
            !settings.audio_low_pass || overrides.launch.audio_character != 2)
        {
            return false;
        }
    }
    profile.Disable(settings, overrides);
    return settings.internal_res == engine::Settings{}.internal_res &&
           overrides.launch.internal_res == engine::Settings{}.internal_res;
}
}

int main()
{
    const auto folder = test_util::MakeTempDir("bof3-mod-profile");
    const bool saved = CheckSaving(folder / "base.toml") && CheckSavedEdit(folder / "edit.toml") &&
                       CheckGlow(folder / "glow.toml") && CheckCanonicalProfile();
    std::filesystem::remove_all(folder);
    if (!saved || !CheckSwitch() || !CheckRejection())
    {
        std::fputs("Profile persistence, switching or validation failed\n", stderr);
        return 1;
    }
    return 0;
}
