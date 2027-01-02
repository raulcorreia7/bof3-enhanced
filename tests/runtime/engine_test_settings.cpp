#include "compat/psx/cdrom/cd.h"
#include "compat/psx/memcard/memcard.h"
#include "engine/core/build_info.h"
#include "engine/core/clock.h"
#include "engine/core/fs/fs.h"
#include "engine/input/keybindings.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/screens/overlay.h"
#include "engine_test_common.h"
#include "hosts/enhanced/session.h"
#include "scaling/constants.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/gameplay.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::test
{
namespace fs = std::filesystem;

namespace
{
void CheckBasicOptions()
{
    const Options cue = Parse({"bof3", "/discs/Breath of Fire III (USA).cue"});
    CHECK(cue.disc == "/discs/Breath of Fire III (USA).cue");

    const Options flags = Parse({"bof3", "--disc", "/tree", "--config", "/cfg/bof3.toml",
                                 "--list-missing", "--dump-vram", "90", "out.ppm", "--load-only"});
    CHECK((flags.disc == "/tree" && flags.config == "/cfg/bof3.toml"));
    CHECK((flags.list_missing && flags.load_only));
    CHECK((flags.dump_at.size() == 1 && flags.dump_at[0].offset == 90 &&
           flags.dump_path == "out.ppm"));
    CHECK((flags.internal_res == 1 && !flags.internal_res_given));

    const Options scaled = Parse({"bof3", "--internal-res", "4", "--dump-vram", "90", "out.ppm"});
    CHECK((scaled.internal_res == 4 && scaled.internal_res_given));
    CHECK(Parse({"bof3", "--seed", "7"}).soak_seed == 7);

    const std::string temp_dir = fs::temp_directory_path().string();
    CHECK(Parse({"bof3", temp_dir}).disc == temp_dir);

    const Options quiet = Parse({"bof3", "-q", "-q", "--log-level", "debug", "--log-channel",
                                 "cd=debug,spu=off", "--log-file", "/l.log"});
    CHECK((quiet.verbosity == -2 && quiet.log_level == "debug" &&
           quiet.log_channels == "cd=debug,spu=off" && quiet.log_file == "/l.log"));
    CHECK(Parse({"bof3", "--verbose", "-v"}).verbosity == 2);

    CHECK(Parse({"bof3", "notes.txt"}).disc == "notes.txt");
    CHECK(Parse({"bof3", "missing/BIN/"}).disc == "missing/BIN/");
    CHECK(Parse({"bof3", "--disc=missing/BIN"}).disc == "missing/BIN");
    CHECK(Parse({"bof3", "--set", "disc.path=missing/BIN"}).disc == "missing/BIN");
    CHECK(!Parse({"bof3", ""}).parse_error.empty());
    CHECK(!Parse({"bof3", "--disc="}).parse_error.empty());
    CHECK(Parse({"bof3", "--renderer=auto"}).renderer == "auto");
    CHECK(Parse({"bof3", "--renderer=vulkan"}).renderer == "vulkan");
    CHECK(!Parse({"bof3", "--renderer=opengles"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--renderer=gles"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--renderer=opengl"}).parse_error.empty());
    CHECK(Parse({"bof3", "--renderer=software"}).renderer == "software");
    CHECK(Parse({"bof3", "--renderer", "vulkan"}).renderer == "vulkan");
    CHECK(!Parse({"bof3", "--renderer=bogus"}).parse_error.empty());
    const Options none = Parse({"bof3"});
    CHECK((none.disc.empty() && none.config.empty() && !none.load_only && none.dump_at.empty() &&
           none.internal_res == 0 && none.soak_seed == 0 && none.renderer.empty()));
}

void CheckObserveOptions()
{
    const Options observed =
        Parse({"bof3", "--headless", "--seed", "3", "--frames", "600", "--until",
               "image:emi/title/game/01", "--shot", "10,image:emi/title/game/01+20", "--vram-dump",
               "--fast-cd-load", "--vanilla"});
    CHECK((observed.headless && observed.soak_seed == 3 && observed.frames == 600));
    CHECK((observed.until_image == "emi/title/game/01" && observed.vram_dump && observed.vanilla));
    CHECK(observed.fast_cd_load);
    CHECK(!observed.shot_present);
    const Options presented = Parse({"bof3", "--headless", "--shot-present=1920x1080", "--shot",
                                     "60,120", "--internal-res", "4"});
    CHECK((presented.parse_error.empty() && presented.shots.size() == 2 &&
           presented.internal_res == 4 && presented.shot_present &&
           presented.shot_present->width == 1920 && presented.shot_present->height == 1080));
    CHECK(Parse({"bof3", "--shot", "1", "--shot-present", "1x4096"}).parse_error.empty());
    CHECK((observed.shots.size() == 2 && observed.shots[0].event.empty() &&
           observed.shots[0].offset == 10 && observed.shots[1].event == "image:emi/title/game/01" &&
           observed.shots[1].offset == 20 && observed.internal_res == 1));
    CHECK((observed.out_dir == "build/observe/run" &&
           observed.report == "build/observe/run/report.json"));
    CHECK(Parse({"bof3", "--mute-audio"}).mute_audio);
    CHECK(Parse({"bof3", "--mute-audio=false"}).mute_audio == false);
    const Options sim = Parse({"bof3", "--load-snapshot", "a.bin", "--save-snapshot", "b.bin",
                               "--sim-setup", "case.toml"});
    CHECK((sim.load_snapshot == "a.bin" && sim.save_snapshot == "b.bin" &&
           sim.sim_setup == "case.toml"));
    CHECK(!Parse({"bof3"}).fast_cd_load);
}

void CheckSwitchErrorsAndSaveFlags()
{
    CHECK((Parse({"bof3", "-V"}).version && Parse({"bof3", "--version"}).version));
    CHECK(Parse({"bof3", "--build-info"}).build_info);
    CHECK(Parse({"bof3", "--internal-res=4"}).internal_res == 4);
    CHECK(Parse({"bof3", "--fullscreen"}).fullscreen_override == true);
    CHECK(Parse({"bof3", "--windowed"}).fullscreen_override == false);

    const Options save_opt =
        Parse({"bof3", "--save-export", "c.mcr", "out.toml", "--slot", "2", "--format", "json"});
    CHECK((save_opt.save_cmd == "export" && save_opt.save_mcr == "c.mcr" &&
           save_opt.save_io == "out.toml" && save_opt.save_slot == 2 &&
           save_opt.save_format == "json"));

    const Options typo = Parse({"bof3", "--headles"});
    CHECK(typo.parse_error.find("--headless") != std::string::npos);
    CHECK(!Parse({"bof3", "--definitely-not-a-switch"}).parse_error.empty());
}

} // namespace

void CheckCommandLine()
{
    CheckBasicOptions();
    CheckObserveOptions();
    CheckSwitchErrorsAndSaveFlags();
}

namespace
{
void CheckExtendedSettingsAndRebinds(const fs::path& file, const Settings& base, Keybindings& kept)
{
    Settings fast_cd = base;
    fast_cd.fast_cd_load = true;
    CHECK(EffectiveFastCdLoad(Options{}, fast_cd));
    CHECK(!EffectiveFastCdLoad(Options{}, base));
    CHECK(EffectiveFastCdLoad(Parse({"bof3", "--fast-cd-load"}), base));

    kept.keys[static_cast<std::size_t>(InputAction::FastForward)] = {"LShift"};
    kept.pad[static_cast<std::size_t>(InputAction::QuickSave)] = {"guide+north"};
    kept.sticks.left_deadzone = 0.30F;
    kept.confirm_layout = ConfirmLayout::Japanese;
    CHECK(SaveKeybindingsFile(file, kept));
    Keybindings reloaded_kb;
    std::string error;
    CHECK(LoadKeybindingsFile(file, reloaded_kb, error));
    CHECK(reloaded_kb.EastConfirms(false));
    CHECK(reloaded_kb.keys[static_cast<std::size_t>(InputAction::FastForward)] ==
          std::vector<std::string>{"LShift"});
    CHECK(reloaded_kb.pad[static_cast<std::size_t>(InputAction::QuickSave)] ==
          std::vector<std::string>{"guide+north"});
    CHECK(std::abs(reloaded_kb.sticks.left_deadzone - 0.30F) < 0.01F);
    Keybindings reloaded_again;
    CHECK(LoadKeybindingsFile(file, reloaded_again, error));
    CHECK(reloaded_kb == reloaded_again);
    reloaded_again.keys[static_cast<std::size_t>(InputAction::FastForward)][0] = "RShift";
    CHECK(reloaded_kb != reloaded_again);
    CHECK(ReadSettings(file).disc == "/discs/updated");
}

int NonDefaultChoice(const SettingSpec& spec)
{
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value != spec.default_int)
        {
            return opt.value;
        }
    }
    return spec.default_int;
}

void MutateSettingToNonDefault(const SettingSpec& spec, Settings& mutated)
{
    if (spec.type == SettingType::Bool)
    {
        spec.set_bool(mutated, !spec.default_bool);
    }
    else if (spec.type == SettingType::Choice)
    {
        spec.set_int(mutated, NonDefaultChoice(spec));
    }
    else if (spec.type == SettingType::IntRange)
    {
        const int alt =
            spec.default_int == spec.int_max ? spec.int_min : spec.default_int + spec.int_step;
        spec.set_int(mutated, alt);
    }
    else if (spec.type == SettingType::FloatRange)
    {
        spec.set_float(mutated, spec.default_float > 0.5F ? 0.35F : 0.75F);
    }
    else if (spec.type == SettingType::String && spec.set_string != nullptr)
    {
        spec.set_string(mutated, "test-device");
    }
    else if (spec.type == SettingType::StringList && spec.set_string_list != nullptr)
    {
        spec.set_string_list(mutated, {"https://example.org/catalog.toml"});
    }
}

void CheckSettingMatches(const SettingSpec& spec, const Settings& actual, const Settings& expected)
{
    if (spec.type == SettingType::Bool)
    {
        CHECK(spec.get_bool(actual) == spec.get_bool(expected));
    }
    else if (spec.type == SettingType::Choice || spec.type == SettingType::IntRange)
    {
        CHECK(spec.get_int(actual) == spec.get_int(expected));
    }
    else if (spec.type == SettingType::FloatRange)
    {
        CHECK(std::abs(spec.get_float(actual) - spec.get_float(expected)) < 0.01F);
    }
    else if (spec.type == SettingType::String && spec.get_string != nullptr)
    {
        CHECK(spec.get_string(actual) == spec.get_string(expected));
    }
    else if (spec.type == SettingType::StringList && spec.get_string_list != nullptr)
    {
        CHECK(spec.get_string_list(actual) == spec.get_string_list(expected));
    }
}

int ExpectedVanillaInt(const SettingSpec& spec) noexcept
{
    if (spec.id == "video.internal_res" || spec.id == "video.present_shader")
    {
        return 1;
    }
    if (spec.id == "video.aspect")
    {
        return static_cast<int>(platform::gfx::AspectMode::FitCrt);
    }
    if (spec.id == "video.look_preset" || spec.id == "video.widescreen" ||
        spec.id == "video.texture_policy" || spec.id == "video.tex_3d_filter" ||
        spec.id == "video.pixel_art_smoothing" || spec.id == "video.texture_scale" ||
        spec.id == "video.aa_mode" || spec.id == "video.post_aa" || spec.id == "video.dither" ||
        spec.id == "video.motion_interpolation" || spec.id == "display.battle_occlusion_reveal" ||
        spec.id == "video.ui_font")
    {
        return 0;
    }
    if (spec.id == "video.frame_limit")
    {
        return kFrameLimitFollowVsync;
    }
    if (spec.id == "cheats.field_step_regen" || spec.id == "cheats.field_step_regen_percent" ||
        spec.id == "cheats.monster_level_scaling" || spec.id == "cheats.monster_level_offset" ||
        spec.id == "gameplay.enemy_action_tickets")
    {
        return 0;
    }
    if (spec.id == "cheats.leveling_speed")
    {
        return scaling::kLevelingSpeedNeutralPercent;
    }
    return spec.default_int;
}

void CheckSingleVanillaSetting(const SettingSpec& spec, const Settings& vanilla_check)
{
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        CHECK(!spec.get_bool(vanilla_check));
        return;
    }
    if ((spec.type == SettingType::IntRange || spec.type == SettingType::Choice) &&
        spec.get_int != nullptr)
    {
        CHECK(spec.get_int(vanilla_check) == ExpectedVanillaInt(spec));
        return;
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        CHECK(spec.get_float(vanilla_check) == spec.default_float);
        return;
    }
    if (spec.type == SettingType::String && spec.get_string != nullptr)
    {
        CHECK(spec.get_string(vanilla_check) == spec.default_string);
    }
    if (spec.type == SettingType::StringList && spec.get_string_list != nullptr)
    {
        CHECK(spec.get_string_list(vanilla_check).empty());
    }
}

void CheckVanillaSettingsReset(const Settings& mutated)
{
    Settings vanilla_check = mutated;
    ApplyVanillaSettings(vanilla_check);
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.vanilla_off)
        {
            CheckSingleVanillaSetting(spec, vanilla_check);
        }
    }
}

void CheckRuntimeVideoDefaults(const Settings& def)
{
    runtime::Session app;
    app.settings = def;
    runtime::ApplyRuntimeSettings(app, false);
    const platform::gfx::VideoConfigSnapshot v = platform::gfx::GetVideoConfigSnapshot();
    CHECK((v.internal_res == kAutoInternalRes && v.aspect_mode == platform::gfx::AspectMode::Fit &&
           v.output_filter == platform::gfx::OutputFilter::PixelArtAA &&
           v.tex_3d_filter == platform::gfx::TextureFilter::PixelArtAA &&
           platform::gfx::GetTextureScale() == 4 &&
           v.dither_mode == platform::gfx::DitherMode::Deband && v.color_24bit &&
           !v.present_linear && !v.flash_reduction &&
           v.vsync_mode == platform::gfx::VsyncMode::Auto && !psx::IsFastCdLoadEnabled()));
}

void CheckCompatPreservation(const fs::path& folder)
{
    const fs::path compat = folder / "compat_preserve.toml";
    std::ofstream(compat) << "schema_version = 1\n"
                          << "[display.resolution]\ninternal_res = 4\n"
                          << "[display.rendering]\ntexture_scale = \"2x\"\n"
                          << "[cheats.rewards]\nleveling_speed = 200\n"
                          << "[cheats.scaling]\nmonster_level_scaling = \"close\"\n"
                          << "[audio.volume]\nvolume = 0.75\n";
    Settings loaded = ReadSettings(compat);
    CHECK((loaded.internal_res == 4U && loaded.texture_scale == 2 &&
           loaded.cheats.leveling_speed == 200 &&
           loaded.cheats.monster_level_scaling == runtime::kAreaScalingClose &&
           std::abs(loaded.volume - 0.75F) < 0.01F));
    loaded.volume = 0.5F;
    CHECK(SaveSettings(compat, loaded));
    const Settings saved = ReadSettings(compat);
    CHECK((saved.internal_res == 4U && saved.cheats.leveling_speed == 200 &&
           saved.cheats.monster_level_scaling == runtime::kAreaScalingClose &&
           std::abs(saved.volume - 0.5F) < 0.01F));
    const fs::path legacy = folder / "legacy_drop.toml";
    std::ofstream(legacy) << "schema_version = 1\n"
                          << "[cheats.rewards]\nexp_multiplier = 4\n"
                          << "[cheats.scaling]\narea_exp_scaling = 75\n";
    CHECK(ReadSettings(legacy).cheats == Settings{}.cheats);
    const std::string legacy_text = ReadTestText(legacy);
    CHECK((legacy_text.find("exp_multiplier") == std::string::npos &&
           legacy_text.find("area_exp_scaling") == std::string::npos));
}

void CheckFaithfulDefaultsAndPreservation(const fs::path& folder)
{
    const Settings def{};
    CHECK((
        def.internal_res == kAutoInternalRes && def.window_width == 0U && def.window_height == 0U &&
        def.fullscreen && def.aspect_mode == static_cast<int>(platform::gfx::AspectMode::Fit) &&
        def.widescreen_mode == static_cast<int>(WidescreenMode::Auto) && !def.linear_filter &&
        def.present_shader == static_cast<int>(platform::gfx::OutputFilter::PixelArtAA) &&
        def.tex_3d_filter == static_cast<int>(platform::gfx::TextureFilter::PixelArtAA) &&
        def.pixel_art_smoothing == 2 &&
        def.texture_scale == static_cast<int>(platform::gfx::TextureScale::Scale4x) &&
        def.dither_mode == static_cast<int>(platform::gfx::DitherMode::Deband) && def.color_24bit &&
        def.chroma_smooth && def.aa_mode == static_cast<int>(platform::gfx::AntiAliasMode::Off) &&
        def.post_aa_mode == static_cast<int>(platform::gfx::PostAaMode::Cmaa2) &&
        def.display_effect == 0 && !def.flash_reduction &&
        def.vsync_mode == platform::gfx::kVsyncAuto &&
        def.frame_limit == core::clock::kFrameLimitFollowVsync && def.decoupled_render &&
        def.metrics_hud_mode == 0 && def.precise_geometry &&
        def.motion_interpolation ==
            static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth) &&
        def.battle_occlusion_reveal ==
            static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim) &&
        def.texture_policy == static_cast<int>(platform::gfx::TexturePolicy::Smart) &&
        !def.audio_low_pass && !def.mute_on_focus_loss && def.pause_on_focus_loss &&
        !def.rewind_enabled && def.crash_backup_minutes == 0 && !def.fast_cd_load &&
        def.message_speed == 1 && !def.intro_fade && !def.battle_fast_forward && !def.skip_logo &&
        !def.auto_save_area && !def.turbo_confirm && def.cheats == CheatSettings{} &&
        def.cheats.leveling_speed == 150 &&
        def.cheats.monster_level_scaling == runtime::kAreaScalingDefault));
    CHECK(DetectLookPreset(def) == static_cast<int>(LookPreset::ModernHd));
    CheckRuntimeVideoDefaults(def);
    CheckCompatPreservation(folder);
}

void TestCardWriteReportsTheCommit(const fs::path& dir)
{
    const std::vector<std::uint8_t> card(128U, 0x5AU);
    const fs::path blocker = dir / "not-a-directory";
    CHECK(core::fs::WriteFileAtomic(blocker, card));
    DiskWorker worker;
    worker.Start();
    AsyncCardStore store;
    store.Configure(blocker / "saves", &worker);
    CHECK(!store.Write(0, card));
    store.Configure(dir / "saves", &worker);
    CHECK(store.Write(0, card));
    std::vector<std::uint8_t> read;
    CHECK((store.Read(0, read) == psx::CardReadStatus::Ok && read == card));
    worker.Shutdown();
}

void CheckEnhancedLookPreset(const fs::path& folder)
{
    const int enhanced = static_cast<int>(LookPreset::Enhanced);
    const int custom = static_cast<int>(LookPreset::Custom);
    Settings settings{};
    ApplyLookPreset(settings, static_cast<int>(LookPreset::ModernHd));
    settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Integer);
    settings.widescreen_mode = 2;
    CHECK(ApplySettingAssignment(settings, "video.look_preset=enhanced"));
    CHECK(settings.internal_res == 0U);
    CHECK(settings.aspect_mode == static_cast<int>(platform::gfx::AspectMode::Fit));
    CHECK(settings.widescreen_mode == static_cast<int>(WidescreenMode::Auto));
    CHECK(settings.aa_mode == static_cast<int>(platform::gfx::AntiAliasMode::Off));
    CHECK(settings.tex_3d_filter == static_cast<int>(platform::gfx::TextureFilter::Nearest));
    CHECK(settings.present_shader == static_cast<int>(platform::gfx::OutputFilter::PixelArtAA));
    CHECK((settings.texture_scale == 2 &&
           settings.post_aa_mode == static_cast<int>(platform::gfx::PostAaMode::Cmaa2) &&
           settings.display_effect == 0));
    CHECK((settings.color_24bit && settings.chroma_smooth && settings.precise_geometry));
    CHECK(DetectLookPreset(settings) == enhanced);

    ApplyLookPreset(settings, custom);
    CHECK(DetectLookPreset(settings) == enhanced);

    const fs::path file = folder / "enhanced.toml";
    CHECK(SaveSettings(file, settings));
    CHECK(DetectLookPreset(ReadSettings(file)) == enhanced);

    std::ofstream(file) << "schema_version = 1\n"
                           "[display]\nlook_preset = \"enhanced\"\n"
                           "[display.resolution]\ninternal_res = 7\n";
    const Settings manual = ReadSettings(file);
    CHECK(manual.internal_res == 7U);
    CHECK(manual.present_shader == static_cast<int>(platform::gfx::OutputFilter::PixelArtAA));
    CHECK(DetectLookPreset(manual) == custom);
}

void CheckSteamDeckLookPreset()
{
    Settings settings{};
    ApplyLookPreset(settings, static_cast<int>(LookPreset::ModernHd));
    settings.window_width = 1100U;
    settings.window_height = 700U;
    settings.hud_opacity = 45;
    settings.memcard_slot1 = "my-save.mcr";
    settings.glyph_style = 2;
    settings.skip_logo = true;
    const Options options = Parse({"bof3", "--set", "video.motion_interpolation=smooth", "--set",
                                   "video.look_preset=steam_deck"});
    CHECK(ApplyCliSettingOverrides(options, settings));
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::SteamDeck));
    CHECK((settings.internal_res == kInternalRes2x &&
           settings.aa_mode == static_cast<int>(platform::gfx::AntiAliasMode::Off) &&
           settings.texture_scale == 0 &&
           settings.post_aa_mode == static_cast<int>(platform::gfx::PostAaMode::None) &&
           settings.display_effect == 0 && !settings.decoupled_render &&
           settings.motion_interpolation ==
               static_cast<int>(platform::gfx::MotionInterpolationMode::Standard)));
    CHECK((settings.tex_3d_filter == static_cast<int>(platform::gfx::TextureFilter::Nearest) &&
           settings.present_shader == static_cast<int>(platform::gfx::OutputFilter::PixelArtAA)));
    CHECK((settings.widescreen_mode == static_cast<int>(WidescreenMode::Auto) &&
           settings.aspect_mode == static_cast<int>(platform::gfx::AspectMode::Fit)));
    settings.widescreen_mode = 0;
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Custom));
    CHECK((settings.window_width == 1100U && settings.window_height == 700U &&
           settings.hud_opacity == 45 && settings.memcard_slot1 == "my-save.mcr" &&
           settings.glyph_style == 2 && settings.skip_logo && settings.motion_interpolation == 1));
    ApplyVanillaSettings(settings);
    CHECK((settings.motion_interpolation == 0 && !settings.precise_geometry &&
           !settings.decoupled_render && settings.frame_limit == kFrameLimitFollowVsync &&
           settings.texture_policy == 0 &&
           DetectLookPreset(settings) == static_cast<int>(LookPreset::Vanilla)));
}

void CheckModernHdCleanScene(const Settings& settings)
{
    CHECK((settings.ambient_particles == 0 && settings.day_night_cycle == 0 &&
           settings.weather == 0 && settings.bloom == 0 && settings.depth_of_field == 0 &&
           settings.color_grade == 0 && settings.depth_fog == 0 && settings.rim_lighting == 0 &&
           settings.surface_sheen == 0));
    CHECK((settings.radiance_cascades == 0 && !settings.radiance_all_lighting &&
           settings.soft_shadows == 1 && settings.modern_shadows &&
           settings.shadow_strength == kDefaultShadowStrength && settings.base_light == 100 &&
           settings.experimental_shadow_mode == 0 && !settings.diorama_details &&
           settings.ambient_occlusion == 0 && settings.water_effects == 0 &&
           settings.scene_detail == 0 && settings.contact_shadows == 0 &&
           settings.pbr_micro_relief == 0 && settings.spell_impact_fx == 0 &&
           settings.spell_particles == 0));
}

void CheckHdPresets(const fs::path& folder)
{
    Settings settings{};
    settings.texture_policy = 2;
    settings.widescreen_mode = 1;
    settings.vsync_mode = 2;
    settings.memcard_slot1 = "keep.mcr";
    settings.radiance_cascades = 2;
    settings.soft_shadows = 2;
    settings.ambient_occlusion = 2;
    settings.scene_detail = 2;
    settings.water_effects = 2;
    settings.ambient_particles = 2;
    settings.day_night_cycle = 4;
    settings.weather = 2;
    settings.bloom = 2;
    settings.depth_of_field = 2;
    CHECK(ApplySettingAssignment(settings, "video.look_preset=modern_hd"));
    CHECK((settings.internal_res == kAutoInternalRes &&
           settings.texture_scale == static_cast<int>(platform::gfx::TextureScale::Scale4x) &&
           settings.aa_mode == static_cast<int>(platform::gfx::AntiAliasMode::Off)));
    CHECK(settings.battle_occlusion_reveal ==
          static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim));
    CHECK((settings.texture_policy == static_cast<int>(platform::gfx::TexturePolicy::Smart) &&
           settings.widescreen_mode == static_cast<int>(WidescreenMode::Auto) &&
           settings.motion_interpolation == 2 && settings.decoupled_render &&
           settings.precise_geometry && settings.vsync_mode == 2));
    CHECK((settings.present_shader == static_cast<int>(platform::gfx::OutputFilter::PixelArtAA) &&
           settings.tex_3d_filter == static_cast<int>(platform::gfx::TextureFilter::PixelArtAA) &&
           settings.pixel_art_smoothing == 2 &&
           settings.post_aa_mode == static_cast<int>(platform::gfx::PostAaMode::Cmaa2) &&
           settings.dither_mode == static_cast<int>(platform::gfx::DitherMode::Deband)));
    CheckModernHdCleanScene(settings);
    const auto file = folder / "modern-hd.toml";
    CHECK(SaveSettings(file, settings));
    CHECK(DetectLookPreset(ReadSettings(file)) == static_cast<int>(LookPreset::ModernHd));
    settings.radiance_cascades = 1;
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Custom));
    settings.radiance_cascades = 0;
    settings.battle_occlusion_reveal = static_cast<int>(platform::gfx::BattleOcclusionMode::Off);
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Custom));
    settings.battle_occlusion_reveal =
        static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim);
    settings.texture_policy = 1;
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Custom));
    std::ofstream(file) << "schema_version = 1\n"
                           "[display]\nlook_preset = \"modern_hd\"\n"
                           "[display.resolution]\ninternal_res = 4\n";
    CHECK(ReadSettings(file).internal_res == 4U);
}

void CheckHardwareProbeBudgets()
{
    constexpr int kRam1Gb = 1024;
    constexpr int kRam4Gb = 4096;
    constexpr int kRam8Gb = 8192;
    constexpr int kRam16Gb = 16384;
    constexpr int kRewind8Mb = 8;
    constexpr int kRewind16Mb = 16;
    constexpr std::uint64_t kBytesPerMiB = 1024ULL * 1024ULL;
    constexpr std::uint64_t kCache8MiB = 8ULL * kBytesPerMiB;
    constexpr std::uint64_t kCache16MiB = 16ULL * kBytesPerMiB;
    constexpr std::uint64_t kCache32MiB = 32ULL * kBytesPerMiB;
    constexpr std::uint64_t kCache64MiB = 64ULL * kBytesPerMiB;

    CHECK(RecommendedRewindMemoryMb(0) == kDefaultRewindMemoryMb);
    CHECK(RecommendedRewindMemoryMb(kRam1Gb) == kRewind8Mb);
    CHECK(RecommendedRewindMemoryMb(kRam4Gb) == kRewind8Mb);
    CHECK(RecommendedRewindMemoryMb(kRam8Gb) == kRewind16Mb);
    CHECK(RecommendedRewindMemoryMb(kRam16Gb) == kDefaultRewindMemoryMb);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(0) == kCache64MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam1Gb) == kCache8MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam4Gb) == kCache16MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam8Gb) == kCache32MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam16Gb) == kCache64MiB);
}

void CheckHardwareDefaultsNeverPickLookPreset(const fs::path& folder)
{
    constexpr int kDualCore = 2;
    constexpr int kQuadCore = 4;
    constexpr int kRam4Gb = 4096;
    constexpr int kRam16Gb = 16384;
    constexpr int kRewind8Mb = 8;

    CheckHardwareProbeBudgets();
    Settings capable{};
    capable.texture_scale = 4;
    ApplyHardwareDefaultSettings(
        capable,
        {.logical_cpus = kQuadCore, .system_ram_mib = kRam16Gb, .software_renderer = false});
    CHECK((capable.internal_res == kAutoInternalRes &&
           capable.aspect_mode == static_cast<int>(platform::gfx::AspectMode::Fit) &&
           capable.widescreen_mode == static_cast<int>(WidescreenMode::Auto) &&
           capable.texture_scale == 4 && capable.rewind_memory_mb == kDefaultRewindMemoryMb));
    CHECK(DetectLookPreset(capable) == static_cast<int>(LookPreset::ModernHd));

    Settings low_end{};
    low_end.rewind_enabled = true;
    low_end.internal_res = 2U;
    low_end.widescreen_mode = 2;
    ApplyHardwareDefaultSettings(
        low_end,
        {.logical_cpus = kDualCore, .system_ram_mib = kRam4Gb, .software_renderer = false});
    CHECK((low_end.internal_res == 2U && low_end.widescreen_mode == 2 && low_end.rewind_enabled));
    CHECK(low_end.rewind_memory_mb == kRewind8Mb);

    Settings deck{};
    ApplyHardwareDefaultSettings(deck, {.logical_cpus = kQuadCore,
                                        .system_ram_mib = kRam16Gb,
                                        .software_renderer = false,
                                        .steam_deck = true});
    // Steam Deck defaults to the handheld-tuned SteamDeck look preset.
    CHECK(DetectLookPreset(deck) == static_cast<int>(LookPreset::SteamDeck));
    CHECK((deck.internal_res == kInternalRes2x &&
           deck.aa_mode == static_cast<int>(platform::gfx::AntiAliasMode::Off) &&
           deck.texture_scale == 0 && !deck.decoupled_render));
    const fs::path file = folder / "hardware-defaults.toml";
    CHECK(SaveSettings(file, deck));
    CHECK(DetectLookPreset(ReadSettings(file)) == static_cast<int>(LookPreset::SteamDeck));
}

void CheckSettingsTableRoundTrip(const fs::path& folder)
{
    Settings mutated;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.save_in_bulk)
        {
            MutateSettingToNonDefault(spec, mutated);
        }
    }
    const fs::path table_file = folder / "table_roundtrip.toml";
    CHECK(SaveSettings(table_file, mutated));
    const Settings reloaded = ReadSettings(table_file);
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.save_in_bulk)
        {
            CheckSettingMatches(spec, reloaded, mutated);
        }
    }
    CheckVanillaSettingsReset(mutated);
    CheckFaithfulDefaultsAndPreservation(folder);
    TestCardWriteReportsTheCommit(folder);
    CheckEnhancedLookPreset(folder);
    CheckSteamDeckLookPreset();
    CheckHdPresets(folder);
    CheckHardwareDefaultsNeverPickLookPreset(folder);
}

void CheckHUDOptions(std::string_view help_all)
{
    CHECK(help_all.find("Performance HUD layout (off, simple, or detailed)") !=
          std::string_view::npos);
    Settings hud;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--hud-mode", "Detailed"}), hud));
    CHECK(hud.metrics_hud_mode == 2);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--hud-mode=1"}), hud));
    CHECK(hud.metrics_hud_mode == 1);
    CHECK(ApplyCliSettingOverrides(
        Parse({"bof3", "--hud-mode", "2", "--set", "video.metrics_hud_mode=off"}), hud));
    CHECK(hud.metrics_hud_mode == 0);
}

void CheckSettingLookupInvariants(const std::string& help_all)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        CHECK((FindSetting(spec.id) == &spec &&
               FindSettingByKey(SettingConfigSection(spec), SettingConfigKey(spec)) == &spec));
        if (!spec.cli_flag.empty())
        {
            CHECK((FindSettingByCliFlag(spec.cli_flag) == &spec &&
                   help_all.find(spec.cli_flag) != std::string::npos));
        }
    }
}

void CheckDebugNoClipSetting()
{
    Settings s{};
    CHECK(!s.debug_noclip);
    CHECK(!s.cheats.debug_noclip);
    const SettingSpec* spec = FindSetting("debug.noclip");
    CHECK(spec != nullptr);
    if (spec == nullptr)
    {
        return;
    }
    CHECK(spec->type == SettingType::Bool);
    CHECK(spec->vanilla_off);
    CHECK(spec->menu_page == SettingPage::Developer);
    CHECK(SettingConfigSection(*spec) == "system.developer");
    CHECK(SettingConfigKey(*spec) == "noclip");
    spec->set_bool(s, true);
    CHECK(s.debug_noclip);
    CHECK(s.cheats.debug_noclip);
    CHECK(spec->get_bool(s));
    ApplyVanillaSettings(s);
    CHECK(!s.debug_noclip);
    CHECK(!s.cheats.debug_noclip);
}

void CheckPartyChangeAnywhereSetting()
{
    Settings s{};
    CHECK(s.cheats.party_change_anywhere == runtime::kPartyChangeOff);
    const SettingSpec* spec = FindSetting("cheats.party_change_anywhere");
    CHECK(spec != nullptr);
    if (spec == nullptr)
    {
        return;
    }
    CHECK(spec->type == SettingType::Choice);
    CHECK(spec->vanilla_off);
    CHECK(spec->choices.size() == 3U);
    ApplyGameplayPreset(s, static_cast<int>(GameplayPreset::Balanced));
    CHECK(s.cheats.party_change_anywhere == runtime::kPartyChangeJoined);
    ApplyGameplayPreset(s, static_cast<int>(GameplayPreset::Off));
    CHECK(s.cheats.party_change_anywhere == runtime::kPartyChangeOff);
    spec->set_int(s, runtime::kPartyChangeAll);
    CHECK(s.cheats.party_change_anywhere == runtime::kPartyChangeAll);
    ApplyVanillaSettings(s);
    CHECK(s.cheats.party_change_anywhere == runtime::kPartyChangeOff);

    // Clean 5 gameplay presets, 5 scaling curves, canonical choice names, and Basic AI Director.
    CHECK(FindSetting("cheats.scaling_preset") == nullptr);
    CHECK(FindSetting("cheats.overdrive_scaling") == nullptr);
    const SettingSpec* mode_spec = FindSetting("gameplay.mode_preset");
    const SettingSpec* curve_spec = FindSetting("cheats.scaling_curve");
    const SettingSpec* dir_spec = FindSetting("cheats.dragon_trial_director");
    CHECK((mode_spec != nullptr && mode_spec->choices.size() == 6U));
    CHECK((curve_spec != nullptr && curve_spec->choices.size() == 5U));
    CHECK((dir_spec != nullptr && dir_spec->menu_tier == SettingTier::Basic));

    for (const auto& [name, expected] : std::array<std::pair<std::string_view, GameplayPreset>, 5>{{
             {"off", GameplayPreset::Off},
             {"balanced", GameplayPreset::Balanced},
             {"dynamic", GameplayPreset::Dynamic},
             {"challenge", GameplayPreset::Challenge},
             {"overdrive", GameplayPreset::Overdrive},
         }})
    {
        Settings preset_s{};
        CHECK(ApplySettingAssignment(preset_s, std::format("gameplay.mode_preset={}", name)));
        CHECK(DetectGameplayPreset(preset_s) == static_cast<int>(expected));
    }

    for (const auto& [name, expected] : std::array<std::pair<std::string_view, int>, 5>{{
             {"off", 0},
             {"balanced", 1},
             {"dynamic", 2},
             {"challenge", 3},
             {"overdrive", 4},
         }})
    {
        Settings curve_s{};
        CHECK(ApplySettingAssignment(curve_s, std::format("cheats.scaling_curve={}", name)));
        CHECK(curve_s.cheats.scaling_curve == expected);
    }

    Settings dir_s{};
    CHECK(ApplySettingAssignment(dir_s, "cheats.dragon_trial_director=standard"));
    CHECK((dir_s.cheats.dragon_trial_director == runtime::kDirectorStandard &&
           dir_s.cheats.difficulty_scaling_mode == runtime::kDifficultyModeDragonTrial));

    Settings ch_s{};
    ApplyGameplayPreset(ch_s, static_cast<int>(GameplayPreset::Challenge));
    CHECK((ch_s.cheats.field_step_regen == runtime::kFieldStepRegenCustom &&
           ch_s.cheats.field_step_regen_percent == 25 &&
           DetectGameplayPreset(ch_s) == static_cast<int>(GameplayPreset::Challenge)));

    // Distinct scaling % defaults across all 5 curves on both mode_preset and scaling_curve.
    struct CurveExpect
    {
        std::string_view name;
        int stat_pct;
        int regen_pct;
        int spell_crit;
        int ap_pct;
    };

    constexpr std::array<CurveExpect, 5> kCurveExpects = {{
        {"off", 0, 0, 0, 100},
        {"balanced", 100, 100, 5, 100},
        {"dynamic", 125, 125, 10, 100},
        {"challenge", 125, 50, 5, 125},
        {"overdrive", 150, 150, 15, 75},
    }};
    for (const CurveExpect& ex : kCurveExpects)
    {
        Settings by_preset{};
        CHECK(ApplySettingAssignment(by_preset, std::format("gameplay.mode_preset={}", ex.name)));
        CHECK((by_preset.cheats.magic_int_scaling == ex.stat_pct &&
               by_preset.cheats.healing_int_scaling == ex.stat_pct &&
               by_preset.cheats.skill_pwr_scaling == ex.stat_pct &&
               by_preset.cheats.crit_agi_scaling == ex.stat_pct &&
               by_preset.cheats.turn_speed_scaling == ex.stat_pct &&
               by_preset.cheats.battle_regen_percent == ex.regen_pct &&
               by_preset.cheats.spell_crit_percent == ex.spell_crit &&
               by_preset.cheats.ap_cost_percent == ex.ap_pct &&
               by_preset.cheats.dragon_ap_percent == ex.ap_pct));

        Settings by_curve{};
        CHECK(ApplySettingAssignment(by_curve, std::format("cheats.scaling_curve={}", ex.name)));
        CHECK((by_curve.cheats.magic_int_scaling == ex.stat_pct &&
               by_curve.cheats.healing_int_scaling == ex.stat_pct &&
               by_curve.cheats.skill_pwr_scaling == ex.stat_pct &&
               by_curve.cheats.crit_agi_scaling == ex.stat_pct &&
               by_curve.cheats.turn_speed_scaling == ex.stat_pct &&
               by_curve.cheats.battle_regen_percent == ex.regen_pct &&
               by_curve.cheats.spell_crit_percent == ex.spell_crit &&
               by_curve.cheats.ap_cost_percent == ex.ap_pct &&
               by_curve.cheats.dragon_ap_percent == ex.ap_pct));
    }

    // Customizing sliders after picking a scaling curve survives SaveSettings -> LoadSettings.
    Settings custom_curve{};
    CHECK(ApplySettingAssignment(custom_curve, "cheats.scaling_curve=dynamic"));
    custom_curve.cheats.magic_int_scaling = 175;
    custom_curve.cheats.ap_cost_percent = 50;
    const fs::path curve_toml = fs::temp_directory_path() / "bof3-test-curve-custom-roundtrip.toml";
    CHECK(SaveSettings(curve_toml, custom_curve));
    const Settings reloaded_curve = ReadSettings(curve_toml);
    CHECK((reloaded_curve.cheats.scaling_curve == 2 &&
           reloaded_curve.cheats.magic_int_scaling == 175 &&
           reloaded_curve.cheats.ap_cost_percent == 50 &&
           reloaded_curve.cheats.healing_int_scaling == 125));
    std::error_code rm_ec;
    fs::remove(curve_toml, rm_ec);
}

void CheckSettingsTableDocsAndCli()
{
    const runtime::Game test_game{
        .title = "Test Game",
        .short_name = "TEST",
        .serial = "SLUS-00001",
        .region = "USA",
        .boot_exe = "SLUS_000.01",
        .config_name = "bof3",
    };
    const std::string help_all = HelpText(true, test_game);
    CheckHUDOptions(help_all);
    CheckSettingLookupInvariants(help_all);
    CheckDebugNoClipSetting();
    CheckPartyChangeAnywhereSetting();
    if (const SettingSpec* ff = FindSetting("qol.fast_forward_speed");
        ff != nullptr && ff->normalize_int != nullptr)
    {
        CHECK(ff->normalize_int(0) == 0);
        CHECK(ff->normalize_int(1) == 1);
        CHECK(ff->normalize_int(2) == 2);
        CHECK(ff->normalize_int(3) == 3);
        CHECK(ff->normalize_int(4) == 4);
        CHECK(ff->normalize_int(5) == 5);
        CHECK(ff->normalize_int(8) == 8);
        CHECK(ff->normalize_int(16) == 16);
        CHECK(ff->normalize_int(32) == 32);
        CHECK(ff->normalize_int(64) == 64);
        CHECK(ff->normalize_int(100) == 100);
        CHECK(ff->normalize_int(999) == 100);
    }
}

void CheckSafeAreaEdgeCases()
{
    constexpr platform::gfx::PresentRect kEmptyDst{0, 0, 0, 0};
    CHECK(platform::gfx::MapSafeAreaToDrawable({0, 0, 100, 100}, 100, 100, 0, 0) == kEmptyDst);
    CHECK(platform::gfx::MapSafeAreaToDrawable({0, 0, 100, 100}, 100, 100, -10, -10) == kEmptyDst);
    const platform::gfx::PresentRect hidpi125 =
        platform::gfx::MapSafeAreaToDrawable({10, 20, 780, 410}, 800, 450, 1000, 562);
    CHECK((hidpi125.x >= 0 && hidpi125.y >= 0 && hidpi125.w > 0 && hidpi125.h > 0 &&
           hidpi125.x + hidpi125.w <= 1000 && hidpi125.y + hidpi125.h <= 562));
    const platform::gfx::PresentRect hidpi150 =
        platform::gfx::MapSafeAreaToDrawable({10, 20, 780, 410}, 800, 450, 1200, 675);
    CHECK((hidpi150.x >= 0 && hidpi150.y >= 0 && hidpi150.w > 0 && hidpi150.h > 0 &&
           hidpi150.x + hidpi150.w <= 1200 && hidpi150.y + hidpi150.h <= 675));
    const platform::gfx::PresentRect hidpi250 =
        platform::gfx::MapSafeAreaToDrawable({10, 20, 780, 410}, 800, 450, 2000, 1125);
    CHECK((hidpi250.x >= 0 && hidpi250.y >= 0 && hidpi250.w > 0 && hidpi250.h > 0 &&
           hidpi250.x + hidpi250.w <= 2000 && hidpi250.y + hidpi250.h <= 1125));
    const platform::gfx::PresentRect overflow = platform::gfx::MapSafeAreaToDrawable(
        {std::numeric_limits<int>::max() - 4, 0, 100, 100}, 800, 450, 1600, 900);
    CHECK((overflow.x >= 0 && overflow.y >= 0 && overflow.w > 0 && overflow.h > 0 &&
           overflow.x + overflow.w <= 1600 && overflow.y + overflow.h <= 900));
}

void CheckPresentLayoutEdgeCases(const platform::gfx::PresentRect& full, float aspect_4x3)
{
    using platform::gfx::AspectMode;
    constexpr std::array<AspectMode, 5> kModes = {
        AspectMode::Fit,      AspectMode::FitCrt,  AspectMode::Integer,
        AspectMode::ZoomFill, AspectMode::Stretch,
    };
    constexpr platform::gfx::PresentRect kEmptyDst{0, 0, 0, 0};
    for (const AspectMode mode : kModes)
    {
        CHECK(platform::gfx::ComputePresentLayout(mode, 0, 0, full, 320, 240, aspect_4x3).dst ==
              kEmptyDst);
        CHECK(
            platform::gfx::ComputePresentLayout(mode, -640, 360, full, 320, 240, aspect_4x3).dst ==
            kEmptyDst);
        CHECK(platform::gfx::ComputePresentLayout(mode, 640, 0, full, 320, 240, aspect_4x3).dst ==
              kEmptyDst);
    }
    constexpr std::array<float, 4> kBadAspects = {
        0.0F,
        -1.0F,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
    };
    for (const float bad_aspect : kBadAspects)
    {
        for (const AspectMode mode : kModes)
        {
            const platform::gfx::PresentLayout got =
                platform::gfx::ComputePresentLayout(mode, 1280, 720, full, 320, 240, bad_aspect);
            CHECK((got.dst.x >= 0 && got.dst.y >= 0 && got.dst.w >= 1 && got.dst.h >= 1 &&
                   got.dst.x + got.dst.w <= 1280 && got.dst.y + got.dst.h <= 720));
        }
    }
    // 32:9 ultrawide, 9:32 portrait, and 1x1 micro-window stay strictly bounded.
    constexpr float kWide32x9Aspect = 854.0F / 240.0F;
    for (const AspectMode mode : kModes)
    {
        const platform::gfx::PresentLayout wide =
            platform::gfx::ComputePresentLayout(mode, 5120, 1440, full, 854, 240, kWide32x9Aspect);
        CHECK((wide.dst.x >= 0 && wide.dst.y >= 0 && wide.dst.w >= 1 && wide.dst.h >= 1 &&
               wide.dst.x + wide.dst.w <= 5120 && wide.dst.y + wide.dst.h <= 1440));
        const platform::gfx::PresentLayout tall =
            platform::gfx::ComputePresentLayout(mode, 1080, 3840, full, 320, 240, aspect_4x3);
        CHECK((tall.dst.x >= 0 && tall.dst.y >= 0 && tall.dst.w >= 1 && tall.dst.h >= 1 &&
               tall.dst.x + tall.dst.w <= 1080 && tall.dst.y + tall.dst.h <= 3840));
        const platform::gfx::PresentLayout tiny =
            platform::gfx::ComputePresentLayout(mode, 1, 1, full, 320, 240, kWide32x9Aspect);
        CHECK((tiny.dst.x == 0 && tiny.dst.y == 0 && tiny.dst.w == 1 && tiny.dst.h == 1));
    }
    CheckSafeAreaEdgeCases();
}

} // namespace

void CheckPresentLayout()
{
    using platform::gfx::AspectMode;
    using platform::gfx::PresentLayout;
    using platform::gfx::PresentRect;
    constexpr PresentRect kFull{0, 0, 320, 240};
    constexpr PresentRect kCrop{0, 30, 320, 180};
    constexpr float k4x3 = 4.0F / 3.0F;

    struct Case
    {
        int w;
        int h;
        AspectMode mode;
        PresentRect src;
        PresentRect dst;
    };

    constexpr std::array<Case, 20> kCases = {{
        {640, 360, AspectMode::Fit, kFull, {80, 0, 480, 360}},
        {640, 360, AspectMode::Integer, kFull, {160, 60, 320, 240}},
        {640, 360, AspectMode::Stretch, kFull, {0, 0, 640, 360}},
        {640, 360, AspectMode::ZoomFill, kCrop, {0, 0, 640, 360}},
        {1280, 720, AspectMode::Fit, kFull, {160, 0, 960, 720}},
        {1280, 720, AspectMode::Integer, kFull, {160, 0, 960, 720}},
        {1280, 720, AspectMode::Stretch, kFull, {0, 0, 1280, 720}},
        {1280, 720, AspectMode::ZoomFill, kCrop, {0, 0, 1280, 720}},
        {1920, 1080, AspectMode::Fit, kFull, {240, 0, 1440, 1080}},
        {1920, 1080, AspectMode::Integer, kFull, {320, 60, 1280, 960}},
        {1920, 1080, AspectMode::Stretch, kFull, {0, 0, 1920, 1080}},
        {1920, 1080, AspectMode::ZoomFill, kCrop, {0, 0, 1920, 1080}},
        {2560, 1080, AspectMode::Fit, kFull, {560, 0, 1440, 1080}},
        {2560, 1080, AspectMode::Integer, kFull, {640, 60, 1280, 960}},
        {2560, 1080, AspectMode::Stretch, kFull, {0, 0, 2560, 1080}},
        {2560, 1080, AspectMode::ZoomFill, {0, 52, 320, 135}, {0, 0, 2560, 1080}},
        {1080, 1920, AspectMode::Fit, kFull, {0, 555, 1080, 810}},
        {1080, 1920, AspectMode::Integer, kFull, {60, 600, 960, 720}},
        {1080, 1920, AspectMode::Stretch, kFull, {0, 0, 1080, 1920}},
        {1080, 1920, AspectMode::ZoomFill, {92, 0, 135, 240}, {0, 0, 1080, 1920}},
    }};
    for (const Case& c : kCases)
    {
        const PresentLayout got =
            platform::gfx::ComputePresentLayout(c.mode, c.w, c.h, kFull, 320, 240, k4x3);
        CHECK((got.src == c.src && got.dst == c.dst));
    }
    CheckPresentLayoutEdgeCases(kFull, k4x3);
}

namespace
{
void VerifySceneLightingSavedValues(const Settings& saved)
{
    CHECK((saved.radiance_cascades == 3 && saved.soft_shadows == 1));
    CHECK((saved.light_intensity == 140 && saved.light_reach == 115));
    CHECK((saved.shadow_strength == 80 && saved.rim_lighting == 1));
    CHECK(saved.ambient_occlusion == 3);
    CHECK(saved.pbr_shading == 2);
    CHECK(
        (saved.combat_particles == 3 && saved.status_aura_fx == 1 && saved.battle_modern_fx == 2));
    CHECK((saved.experimental_pbr_mode == 2 && saved.experimental_shadow_mode == 2 &&
           saved.experimental_spell_aura_mode == 3));
    for (const std::string_view exp_id :
         {"video.experimental_pbr_mode", "video.experimental_shadow_mode",
          "video.experimental_spell_aura_mode"})
    {
        const auto* es = FindSetting(exp_id);
        CHECK(es != nullptr);
        CHECK((es != nullptr && es->experimental));
    }
}

void VerifySceneLightingVanillaReset(Settings& saved)
{
    ApplyVanillaSettings(saved);
    CHECK((saved.rim_lighting == 0 && saved.ambient_occlusion == 0));
    CHECK((saved.radiance_cascades == 0 && saved.soft_shadows == 0 && !saved.modern_shadows));
    CHECK(saved.base_light == 100);
    CHECK((saved.ambient_particles == 0 && saved.water_effects == 0));
    CHECK((saved.pbr_shading == 0 && saved.combat_particles == 0 && saved.status_aura_fx == 0 &&
           saved.battle_modern_fx == 0));
    CHECK((saved.experimental_pbr_mode == 0 && saved.experimental_shadow_mode == 0 &&
           saved.experimental_spell_aura_mode == 0));
}

void CheckSceneLightingRoundTrip(const fs::path& file)
{
    std::ofstream(file) << R"(schema_version = 1
[display.atmosphere]
radiance_cascades = "high"
soft_shadows = "low"
light_intensity = 140
light_reach = 115
shadow_strength = 80
rim_lighting = "subtle"
light_shafts = "strong"
ambient_occlusion = "high"
ambient_particles = "balanced"
environment_light = true
water_effects = "subtle"
footstep_particles = "strong"
pbr_shading = "balanced"
shadow_maps = "strong"
combat_particles = "strong"
status_aura_fx = "subtle"
battle_modern_fx = "balanced"
experimental_pbr_mode = "chrysm_iridescence"
experimental_shadow_mode = "emitter_volumetrics"
experimental_spell_aura_mode = "hybrid_plus"
yoshikawa_style = "balanced"
)";
    const auto loaded = ReadSettings(file);
    CHECK(loaded.radiance_cascades == 3);
    CHECK(loaded.soft_shadows == 1);
    CHECK((loaded.ambient_particles == 2 && loaded.water_effects == 1));
    CHECK(loaded.pbr_shading == 2);
    CHECK((loaded.combat_particles == 3 && loaded.status_aura_fx == 1 &&
           loaded.battle_modern_fx == 2));
    CHECK((loaded.experimental_pbr_mode == 2 && loaded.experimental_shadow_mode == 2 &&
           loaded.experimental_spell_aura_mode == 3));
    CHECK(SaveSettings(file, loaded));
    auto saved = ReadSettings(file);
    VerifySceneLightingSavedValues(saved);
    VerifySceneLightingVanillaReset(saved);
}

void CheckSmartPolicyAndMotionModes(const fs::path& folder)
{
    const Settings defaults{};
    CHECK(defaults.texture_policy == static_cast<int>(platform::gfx::TexturePolicy::Smart));
    CHECK(defaults.motion_interpolation ==
          static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    CHECK((defaults.light_intensity == 65 && defaults.light_reach == 80 &&
           defaults.shadow_strength == kDefaultShadowStrength && defaults.soft_shadows == 1 &&
           defaults.modern_shadows && defaults.base_light == 100 && !defaults.diorama_details &&
           defaults.radiance_cascades == 0 && defaults.ambient_occlusion == 0 &&
           defaults.color_grade == 0 && defaults.experimental_shadow_mode == 0));

    const auto file = folder / "motion-compat.toml";
    std::ofstream(file) << "schema_version = 1\n[display.rendering]\n"
                           "motion_interpolation = \"standard\"\ntexture_policy = \"smart\"\n";
    auto loaded = ReadSettings(file);
    CHECK(loaded.motion_interpolation == 1);
    CHECK(loaded.texture_policy == static_cast<int>(platform::gfx::TexturePolicy::Smart));

    std::ofstream(file) << "schema_version = 1\n[display.rendering]\n"
                           "motion_interpolation = \"off\"\n";
    CHECK(ReadSettings(file).motion_interpolation == 0);

    constexpr std::array<std::pair<std::string_view, int>, 4> kModes = {
        {{"off", 0}, {"standard", 1}, {"smooth", 2}, {"fluid", 3}}};
    for (const auto& [name, value] : kModes)
    {
        Settings s{};
        CHECK(ApplySettingAssignment(s, std::format("video.motion_interpolation={}", name)));
        CHECK(s.motion_interpolation == value);
        CHECK(SaveSettings(file, s));
        CHECK(ReadSettings(file).motion_interpolation == value);
        Settings by_num{};
        CHECK(ApplySettingAssignment(by_num, std::format("video.motion_interpolation={}", value)));
        CHECK(by_num.motion_interpolation == value);
    }
    Settings invalid_motion{};
    CHECK(!ApplySettingAssignment(invalid_motion, "video.motion_interpolation=true"));
    CHECK(!ApplySettingAssignment(invalid_motion, "video.motion_interpolation=false"));
    CHECK(invalid_motion.motion_interpolation ==
          static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
}

void CheckScenePresetAtmosphereDefaults(const fs::path& folder)
{
    for (const std::string_view preset : {"crisp_hd", "hd2d", "hd2d_plus"})
    {
        Settings s{};
        CHECK(ApplySettingAssignment(s, "video.sprite_contours=true"));
        CHECK(s.sprite_contours);
        CHECK(ApplySettingAssignment(s, std::format("video.scene_preset={}", preset)));
        CHECK_FALSE(s.sprite_contours);
        CHECK((!s.diorama_details && s.modern_shadows && s.modern_lighting && s.base_light == 100 &&
               s.experimental_shadow_mode == 0 && s.ambient_particles == 0 && s.weather == 0 &&
               s.day_night_cycle == 0 && s.color_grade == 0 && s.depth_of_field == 0));
        if (preset == "crisp_hd")
        {
            CHECK((s.radiance_cascades == 1 && s.soft_shadows == 1 && s.light_intensity == 75 &&
                   s.light_reach == 90 && s.shadow_strength == 75 && s.ambient_occlusion == 1 &&
                   s.scene_detail == 0 && s.rim_lighting == 0 && s.surface_sheen == 0 &&
                   s.contact_shadows == 1));
        }
        else if (preset == "hd2d")
        {
            CHECK((s.light_intensity == 100 && s.light_reach == 115 && s.shadow_strength == 100));
        }
        else if (preset == "hd2d_plus")
        {
            CHECK((s.light_intensity == 125 && s.light_reach == 135 && s.shadow_strength == 125));
        }
    }
    Settings diorama{};
    const auto* scene = FindSetting("video.scene_preset");
    CHECK(scene != nullptr);
    if (scene == nullptr)
    {
        return;
    }
    CHECK(ApplySettingAssignment(diorama, "video.scene_preset=diorama"));
    CHECK(scene->get_int(diorama) == 5);
    CHECK((diorama.diorama_details && diorama.modern_shadows && diorama.modern_lighting &&
           diorama.radiance_cascades == 3 && !diorama.radiance_all_lighting &&
           diorama.contact_shadows == 3 && diorama.ambient_particles == 1 &&
           diorama.depth_of_field == 0 && diorama.depth_fog == 1 && diorama.bloom == 2 &&
           diorama.spell_particles == 1 && diorama.shadow_strength == 135 &&
           diorama.light_intensity == 130 && diorama.light_reach == 140 &&
           diorama.experimental_shadow_mode == 0 && diorama.color_grade == 0 &&
           diorama.experimental_spell_aura_mode == 0));
    CHECK(diorama.base_light == 100);
    Settings cli{};
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--preset", "diorama"}), cli));
    CHECK(scene->get_int(cli) == scene->get_int(diorama));
    CHECK(ApplySettingAssignment(cli, "video.diorama_details=false"));
    CHECK((!cli.diorama_details && cli.water_effects == diorama.water_effects &&
           cli.color_grade == diorama.color_grade && cli.bloom == diorama.bloom));
    auto changed_look = diorama;
    CHECK(ApplySettingAssignment(changed_look, "video.look_preset=modern_hd"));
    CHECK((changed_look.base_light == 100 && changed_look.modern_shadows &&
           changed_look.soft_shadows == 1 && !changed_look.diorama_details));
    Settings locked{};
    ApplyVanillaSettings(locked);
    CHECK(
        ApplyCliSettingOverrides(Parse({"bof3", "--vanilla", "--set", "video.scene_preset=diorama",
                                        "--set", "video.modern_shadows=true", "--set",
                                        "video.bloom=subtle", "--set", "audio.music_volume=0"}),
                                 locked));
    CHECK((scene->get_int(locked) == 0 && !locked.diorama_details && !locked.modern_shadows &&
           locked.soft_shadows == 0 && locked.base_light == 100 && locked.bloom == 0));
    CHECK(locked.music_volume == 0.0F);
    CHECK(ApplySettingAssignment(diorama, "video.base_light=50"));
    CHECK(scene->get_int(diorama) == 4);
    CHECK(ApplySettingAssignment(diorama, "display.wide_boss_framing=false"));
    CHECK(ApplySettingAssignment(diorama, "video.shadow_strength=0"));
    CHECK(diorama.shadow_strength == 0);
    CHECK(ApplySettingAssignment(diorama, "video.shadow_strength=250"));
    CHECK(ApplySettingAssignment(diorama, "video.light_intensity=300"));
    CHECK(ApplySettingAssignment(diorama, "video.light_reach=250"));
    CHECK((diorama.shadow_strength == 250 && diorama.light_intensity == 300 &&
           diorama.light_reach == 250 && diorama.base_light == 50));
    CHECK(ApplySettingAssignment(diorama, "video.scene_preset=diorama"));
    CHECK(ApplySettingAssignment(diorama, "video.reduced_motion=true"));
    const auto file = folder / "diorama.toml";
    CHECK(SaveSettings(file, diorama));
    const auto saved = ReadSettings(file);
    CHECK((scene->get_int(saved) == 5 && saved.diorama_details && saved.modern_shadows &&
           saved.reduced_motion));
    CHECK((saved.base_light == 100 && !saved.wide_boss_framing));
    CHECK((diorama.weather == 0 && diorama.day_night_cycle == 0));
    diorama.depth_of_field = 1;
    CHECK(scene->get_int(diorama) == 4);
    CHECK(ApplySettingAssignment(diorama, "video.scene_preset=custom"));
    CHECK(diorama.depth_of_field == 1);
    diorama.sprite_contours = true;
    CHECK(ApplySettingAssignment(diorama, "video.scene_preset=vanilla"));
    CHECK_FALSE(diorama.sprite_contours);
    CHECK((scene->get_int(diorama) == 0 && !diorama.diorama_details && !diorama.modern_shadows &&
           diorama.reduced_motion));
    CHECK(ApplySettingAssignment(diorama, "video.diorama_details=true"));
    CHECK(scene->get_int(diorama) == 4);
    CHECK(ApplySettingAssignment(diorama, "video.look_preset=vanilla"));
    CHECK((!diorama.diorama_details && !diorama.modern_shadows && diorama.reduced_motion));
    for (const std::string_view basic_id :
         {"video.modern_lighting", "video.modern_shadows", "video.base_light",
          "video.shadow_strength", "video.experimental_shadow_mode", "video.diorama_details"})
    {
        const auto* spec = FindSetting(basic_id);
        CHECK(spec != nullptr);
        if (spec != nullptr)
        {
            CHECK((spec->menu_tier == SettingTier::Basic && !spec->advanced && spec->vanilla_off));
        }
    }
    const auto* strength_spec = FindSetting("video.shadow_strength");
    CHECK((strength_spec != nullptr && strength_spec->int_min == 0));
    Settings legacy_scene{};
    CHECK(!ApplySettingAssignment(legacy_scene, "video.scene_preset=remastered"));
    CHECK(!ApplySettingAssignment(legacy_scene, "video.scene_preset=moonlit"));
}

void CheckSceneLighting(const fs::path& folder)
{
    CheckSmartPolicyAndMotionModes(folder);
    CheckScenePresetAtmosphereDefaults(folder);
    const auto file = folder / "lighting.toml";
    CheckSceneLightingRoundTrip(file);
    std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\n"
                           "radiance_cascades = \"bright\"\nsoft_shadows = \"none\"\n";
    CHECK((ReadSettings(file).radiance_cascades == 0 && ReadSettings(file).soft_shadows == 1 &&
           ReadSettings(file).modern_shadows));
    std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\nscene_preset = \"night\"\n";
    const auto defaults = ReadSettings(file);
    CHECK((defaults.day_night_cycle == 0 && defaults.weather == 0));
}

void CheckGlowPalette(const fs::path& folder)
{
    const auto file = folder / "glow.toml";
    std::ofstream(file) << "schema_version = 1\n[display.filters]\n"
                           "display_effect = \"cool_shadows\"\n";
    CHECK(ReadSettings(file).display_effect ==
          static_cast<int>(platform::gfx::DisplayEffect::CoolShadows));
    std::ofstream(file) << "schema_version = 1\n[display.filters]\n"
                           "display_effect = \"selective_glow\"\n"
                           "[display.atmosphere]\nglow_colors = [0xC073FF, 0xFFE593]\n";
    const auto loaded = ReadSettings(file);
    const std::array<int, 4> expected{0xC073FF, 0xFFE593, -1, -1};
    CHECK(loaded.display_effect == static_cast<int>(platform::gfx::DisplayEffect::SelectiveGlow));
    CHECK(loaded.glow_colors == expected);
    CHECK(SaveSettings(file, loaded));
    CHECK(ReadSettings(file).glow_colors == expected);
    for (const auto* invalid : {"[1, -1]", "[false]", "[1.0]", "[0x1000000]", "[1,2,3,4,5]"})
    {
        std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\n"
                               "glow_colors = "
                            << invalid << "\n";
        CHECK(ReadSettings(file).glow_colors == Settings{}.glow_colors);
    }
    std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\nglow_colors = []\n";
    CHECK(ReadSettings(file).glow_colors == Settings{}.glow_colors);
}

void CheckInvalidSettingsOverwrite(const fs::path& folder)
{
    const Settings defaults{};
    constexpr std::array<std::pair<std::string_view, std::string_view>, 7> kInvalid = {{
        {"not = [valid", "not = [valid"},
        {"schema_version = 2\n[display.resolution]\ninternal_res = 2\n", "schema_version = 2"},
        {"schema_version = 1\n[display.resolution]\ninternal_res = 9\n", "internal_res = 9"},
        {"schema_version = 1\n[display]\nunknown_key = true\n", "unknown_key"},
        {"schema_version = 1\n[video]\ninternal_res = 2\n", "[video]"},
        {"schema_version = 1\n[glow]\ncolors = [0x123456]\n", "[glow]"},
        {"schema_version = 1\n[cheats]\nsecond_wind = true\n", "second_wind"},
    }};
    const fs::path file = folder / "invalid-reset.toml";
    for (const auto& [text, stale_token] : kInvalid)
    {
        std::ofstream(file) << text;
        const Settings loaded = ReadSettings(file);
        CHECK((loaded.internal_res == defaults.internal_res &&
               loaded.fast_cd_load == defaults.fast_cd_load &&
               loaded.rng_mode == defaults.rng_mode && loaded.cheats == defaults.cheats &&
               loaded.glow_colors == defaults.glow_colors));
        const std::string rewritten = ReadTestText(file);
        CHECK(rewritten.find("schema_version = 1") != std::string::npos);
        CHECK(rewritten.find(stale_token) == std::string::npos);
    }

    const fs::path save_bad = folder / "save-invalid.toml";
    std::ofstream(save_bad) << "not = [valid";
    Settings desired{};
    desired.internal_res = 4U;
    desired.metrics_hud_mode = 1;
    desired.fast_cd_load = true;
    CHECK(SaveSettings(save_bad, desired));
    const Settings saved = ReadSettings(save_bad);
    CHECK((saved.internal_res == 4U && saved.metrics_hud_mode == 1 && saved.fast_cd_load));

    const fs::path section_bad = folder / "section-invalid.toml";
    std::ofstream(section_bad) << "schema_version = 2\n";
    CHECK(UpdateConfigSection(section_bad, "display.resolution", "internal_res = 2\n"));
    const Settings section_saved = ReadSettings(section_bad);
    CHECK((section_saved.internal_res == 2U && section_saved.metrics_hud_mode == 0));
    CHECK(ReadTestText(section_bad).find("schema_version = 1") != std::string::npos);
    CHECK(!UpdateConfigSection(section_bad, "display.resolution", "internal_res = 99\n"));
    CHECK(ReadSettings(section_bad).internal_res == 2U);
}

void CheckFastForwardAndMessageSpeed(const fs::path& folder)
{
    (void)folder;
    const fs::path speed_file = folder / "speed.toml";
    for (const int speed : {0, 1, 2, 3, 4, 5, 7, 8, 16, 32, 64, 100})
    {
        CHECK(UpdateConfigSection(speed_file, "gameplay.speed",
                                  std::format("fast_forward_speed = {}\n", speed)));
        CHECK(std::cmp_equal(ReadSettings(speed_file).fast_forward_speed, speed));
        CHECK(SaveSettings(speed_file, ReadSettings(speed_file)));
        CHECK(std::cmp_equal(ReadSettings(speed_file).fast_forward_speed, speed));
    }
    CHECK(!UpdateConfigSection(speed_file, "gameplay.speed", "fast_forward_speed = -1\n"));
    CHECK(!UpdateConfigSection(speed_file, "gameplay.speed", "fast_forward_speed = 101\n"));
    CHECK(ReadSettings(speed_file).fast_forward_speed == 100U);

    // Adaptive low-power frame-pacing sleep margin convergence, spike, decay, and handheld cap.
    platform::detail::AdaptiveSleepMargin margin{};
    CHECK(
        (margin.EffectiveMarginNs(false) == 180'000 && margin.EffectiveMarginNs(true) == 150'000));
    margin.ObserveOversleep(320'000);
    CHECK((margin.margin_ns >= 320'000 && margin.margin_ns <= 500'000 &&
           margin.EffectiveMarginNs(true) == 150'000));
    margin.ObserveOversleep(900'000);
    CHECK((margin.margin_ns == 500'000 && margin.EffectiveMarginNs(true) == 150'000));
    for (int i = 0; i < 64; ++i)
    {
        margin.ObserveOversleep(40'000);
    }
    CHECK((margin.margin_ns >= 80'000 && margin.margin_ns < 140'000 &&
           margin.EffectiveMarginNs(true) == margin.margin_ns));
    for (const int msg_speed : {0, 1, 2, 4, 10, 32, 64})
    {
        CHECK(UpdateConfigSection(speed_file, "gameplay.qol",
                                  std::format("message_speed = {}\n", msg_speed)));
        CHECK(ReadSettings(speed_file).message_speed == msg_speed);
        CHECK(SaveSettings(speed_file, ReadSettings(speed_file)));
        CHECK(ReadSettings(speed_file).message_speed == msg_speed);
    }
    CHECK(!UpdateConfigSection(speed_file, "gameplay.qol", "message_speed = 65\n"));
    CHECK(FormatSettingValue(ReadSettings(speed_file), "qol.message_speed") == "64");
    CHECK(FormatSettingValue(ReadSettings(speed_file), "qol.fast_forward_speed") == "100");
    CHECK(UpdateConfigSection(speed_file, "gameplay.qol", "fast_story = true\n"));
    CHECK(ReadSettings(speed_file).message_speed == kInstantMessageSpeed);
    CHECK(UpdateConfigSection(speed_file, "gameplay.qol",
                              "fast_story = true\nmessage_speed = \"4\"\n"));
    CHECK(ReadSettings(speed_file).message_speed == 4);
    CHECK(SaveSettings(speed_file, ReadSettings(speed_file)));
    CHECK(ReadSettings(speed_file).message_speed == 4);
    Settings cli_settings;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--fast-story"}), cli_settings));
    CHECK(cli_settings.message_speed == kInstantMessageSpeed);
    constexpr std::array<std::pair<std::string_view, int>, 3> kFastForwardAudioCases{{
        {"time_stretch", 0},
        {"pitch_shift", 1},
        {"mute", 2},
    }};
    for (const auto& [name, value] : kFastForwardAudioCases)
    {
        CHECK(UpdateConfigSection(speed_file, "audio.behavior",
                                  std::format("fast_forward_audio = \"{}\"\n", name)));
        CHECK(ReadSettings(speed_file).fast_forward_audio == value);
    }
    CheckInvalidSettingsOverwrite(folder);
}

void CheckGameplayReplayHeaders()
{
    ReplayHeader replay_scaling;
    CHECK(ParseReplayHeader("leveling=125 monster_scaling=over", replay_scaling));
    Settings replay_settings{};
    Options replay_options{};
    ApplyReplayHeader(replay_scaling, replay_options, replay_settings);
    CHECK((replay_settings.cheats.leveling_speed == 125 &&
           replay_settings.cheats.monster_level_scaling == runtime::kAreaScalingOver));

    ReplayHeader replay;
    CHECK((ParseReplayHeader("rng=lively", replay) && !replay.rng_mode));
    CHECK((ParseReplayHeader("rng=2", replay) && !replay.rng_mode));
    CHECK((ParseReplayHeader("rng=modern", replay) && replay.rng_mode &&
           *replay.rng_mode == static_cast<int>(runtime::RngMode::Modern)));
    CHECK((ParseReplayHeader("rng=lucky", replay) && replay.rng_mode &&
           *replay.rng_mode == static_cast<int>(runtime::RngMode::Lucky)));
    CHECK((ParseReplayHeader("rng=raw_modern", replay) && replay.rng_mode &&
           *replay.rng_mode == static_cast<int>(runtime::RngMode::RawModern)));
    CHECK((ParseReplayHeader("rng=original", replay) && replay.rng_mode &&
           *replay.rng_mode == static_cast<int>(runtime::RngMode::Original)));
}

void CheckGameplayRules(const fs::path& folder)
{
    Settings settings;
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(!settings.fix_item_rollback);
    CHECK(ApplySettingAssignment(settings, "cheats.rng_mode=modern"));
    CHECK(ApplySettingAssignment(settings, "fixes.fix_item_rollback=true"));
    const auto file = folder / "gameplay.toml";
    CHECK(SaveSettings(file, settings));
    settings = ReadSettings(file);
    CHECK(settings.rng_mode == runtime::RngMode::Modern);
    CHECK(settings.fix_item_rollback);
    ApplyVanillaSettings(settings);
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(!settings.fix_item_rollback);
    CHECK(ApplySettingAssignment(settings, "cheats.rng_mode=modern"));
    CHECK(settings.rng_mode == runtime::RngMode::Modern);
    CHECK(SaveSettings(file, settings));
    CHECK(ReadSettings(file).rng_mode == runtime::RngMode::Modern);
    ApplyVanillaSettings(settings);
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "modern"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Modern);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "lucky"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Lucky);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode=raw_modern"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::RawModern);
    CHECK(!ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "4"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::RawModern);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode=original"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(!ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "bogus"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Original);

    for (const char* alias : {"lively", "chaotic", "pcg", "pcg_mix", "xoshiro_mix", "4"})
    {
        Settings untouched{};
        CHECK(!ApplySettingAssignment(untouched, std::format("cheats.rng_mode={}", alias)));
        CHECK(untouched.rng_mode == runtime::RngMode::Original);
    }
    CheckGameplayReplayHeaders();
}

void CheckFrameLimitChoiceTokens(const SettingSpec& frame_limit, const SettingSpec& vsync)
{
    CHECK(MatchSettingChoiceToken(frame_limit, "adaptive") == kFrameLimitAdaptive);
    CHECK(MatchSettingChoiceToken(frame_limit, "vsync") == kFrameLimitFollowVsync);
    CHECK(MatchSettingChoiceToken(frame_limit, "144") == core::clock::kFrameLimitFps144);
    CHECK(MatchSettingChoiceToken(frame_limit, "unlimited") == kFrameLimitUnlimited);
    CHECK(MatchSettingChoiceToken(frame_limit, "45") < 0);
    CHECK(MatchSettingChoiceIntValue(frame_limit, 240) == core::clock::kFrameLimitFps240);
    CHECK(MatchSettingChoiceIntValue(frame_limit, 45) < 0);
    CHECK(MatchSettingChoiceToken(vsync, "auto") == platform::gfx::kVsyncAuto);
    CHECK(MatchSettingChoiceToken(vsync, "off") == platform::gfx::kVsyncOff);
    CHECK(MatchSettingChoiceToken(vsync, "on") == platform::gfx::kVsyncOn);
}

void CheckFrameLimitSaveAndReset(const fs::path& file)
{
    Settings def{};
    CHECK(ApplySettingAssignment(def, "video.frame_limit=144"));
    CHECK(def.frame_limit == core::clock::kFrameLimitFps144);
    CHECK(ApplySettingAssignment(def, "video.vsync=on"));
    CHECK(def.vsync_mode == platform::gfx::kVsyncOn);
    CHECK(SaveSettings(file, def));
    const std::string saved = ReadTestText(file);
    CHECK((saved.find("[display]") != std::string::npos &&
           saved.find("frame_limit = '144'") != std::string::npos &&
           saved.find("vsync = 'on'") != std::string::npos));
    CHECK(saved.find("[video]") == std::string::npos);
    const Settings reread = ReadSettings(file);
    CHECK((reread.frame_limit == core::clock::kFrameLimitFps144 &&
           reread.vsync_mode == platform::gfx::kVsyncOn));

    std::ofstream(file) << "[video]\nvsync = \"auto\"\nframe_limit = 60\n";
    const Settings legacy = ReadSettings(file);
    CHECK((legacy.vsync_mode == platform::gfx::kVsyncAuto &&
           legacy.frame_limit == core::clock::kFrameLimitFollowVsync));
    CHECK(ReadTestText(file).find("[video]") == std::string::npos);
    std::ofstream(file) << "schema_version = 1\n"
                           "[display]\nvsync = \"on\"\nframe_limit = \"90\"\n";
    const Settings canonical = ReadSettings(file);
    CHECK((canonical.vsync_mode == platform::gfx::kVsyncOn &&
           canonical.frame_limit == core::clock::kFrameLimitFps90));
}

void CheckFrameLimitCliAndPresets()
{
    Settings cli{};
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--frame-limit", "120"}), cli));
    CHECK(cli.frame_limit == core::clock::kFrameLimitFps120);
    CHECK(ApplyCliSettingOverrides(
        Parse({"bof3", "--set", "video.frame_limit=unlimited", "--set", "video.vsync=auto"}), cli));
    CHECK((cli.frame_limit == kFrameLimitUnlimited && cli.vsync_mode == platform::gfx::kVsyncAuto));
    CHECK(!ApplyCliSettingOverrides(Parse({"bof3", "--frame-limit", "45"}), cli));

    for (int preset = 0; preset <= static_cast<int>(LookPreset::ModernHd); ++preset)
    {
        Settings styled{};
        styled.widescreen_mode = static_cast<int>(WidescreenMode::Aspect16x9);
        ApplyLookPreset(styled, preset);
        const int expected = preset == static_cast<int>(LookPreset::Vanilla)
                                 ? static_cast<int>(WidescreenMode::Off)
                                 : static_cast<int>(WidescreenMode::Auto);
        CHECK(styled.widescreen_mode == expected);
    }
    Settings modern_hd{};
    ApplyLookPreset(modern_hd, static_cast<int>(LookPreset::ModernHd));
    CHECK(modern_hd.internal_res == kAutoInternalRes);
}

void CheckFrameLimitAndVsync(const fs::path& folder)
{
    Settings def{};
    CHECK(def.vsync_mode == platform::gfx::kVsyncAuto);
    CHECK(def.frame_limit == core::clock::kFrameLimitFollowVsync);
    CHECK(def.decoupled_render);
    CHECK(def.widescreen_mode == static_cast<int>(WidescreenMode::Auto));
    const SettingSpec* frame_limit = FindSetting("video.frame_limit");
    const SettingSpec* vsync = FindSetting("video.vsync");
    const SettingSpec* decoupled = FindSetting("video.decoupled_render");
    CHECK((frame_limit != nullptr && vsync != nullptr && decoupled != nullptr));
    if (frame_limit == nullptr || vsync == nullptr || decoupled == nullptr)
    {
        return;
    }
    CheckFrameLimitChoiceTokens(*frame_limit, *vsync);
    CheckFrameLimitSaveAndReset(folder / "pacing.toml");
    CheckFrameLimitCliAndPresets();

    Settings dec{};
    CHECK(ApplySettingAssignment(dec, "video.decoupled_render=true"));
    CHECK(dec.decoupled_render);
    const fs::path dec_file = folder / "decoupled.toml";
    CHECK(SaveSettings(dec_file, dec));
    const std::string dec_saved = ReadTestText(dec_file);
    CHECK((dec_saved.find("[display]") != std::string::npos &&
           dec_saved.find("decoupled_render = true") != std::string::npos));
    CHECK(ReadSettings(dec_file).decoupled_render);

    Settings cli_dec{};
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--decoupled-render"}), cli_dec));
    CHECK(cli_dec.decoupled_render);
    ApplyVanillaSettings(cli_dec);
    CHECK(!cli_dec.decoupled_render);
    const Options vanilla_opts = Parse({"bof3", "--decoupled-render", "--vanilla"});
    CHECK(vanilla_opts.vanilla);
    Settings cli_vanilla{};
    CHECK(ApplyCliSettingOverrides(vanilla_opts, cli_vanilla));
    ApplyVanillaSettings(cli_vanilla);
    CHECK(!cli_vanilla.decoupled_render);
}

void CheckVideoSettings(const fs::path& folder)
{
    CheckSceneLighting(folder);
    CheckGlowPalette(folder);
    CheckFrameLimitAndVsync(folder);
}

void CheckPackedConfigRejectsInvalidWithoutWriting(const fs::path& folder)
{
    const fs::path user = folder / "packed-user.toml";
    std::ofstream(user) << "schema_version = 1\n[display.resolution]\ninternal_res = 4\n";
    const std::string before = ReadTestText(user);
    Options options;
    options.config = user;

    options.packed_config = "schema_version = 2\n[display.resolution]\ninternal_res = 2\n";
    CHECK(ReadLaunchSettings(options, user).internal_res == Settings{}.internal_res);
    CHECK(ReadTestText(user) == before);

    options.packed_config = "not = [valid";
    CHECK(ReadLaunchSettings(options, user).internal_res == Settings{}.internal_res);
    CHECK(ReadTestText(user) == before);

    options.packed_config = "schema_version = 1\n[video]\ninternal_res = 2\n";
    CHECK(ReadLaunchSettings(options, user).internal_res == Settings{}.internal_res);
    CHECK(ReadTestText(user) == before);

    options.packed_config = "schema_version = 1\n[display.resolution]\ninternal_res = 2\n";
    CHECK(ReadLaunchSettings(options, user).internal_res == 2U);
    CHECK(ReadTestText(user) == before);
}

} // namespace

void CheckSettingsFile()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-options-" + std::to_string(stamp));
    fs::create_directories(folder);

    std::ofstream(folder / "good.toml") << "schema_version = 1\n"
                                        << "[disc]\npath = \"/games/bof3\"\n"
                                        << "[display.resolution]\ninternal_res = 2\n"
                                        << "[display.window]\nwidth = 960\nheight = 720\n"
                                        << "[system.log]\nlevel = \"warn\"\n"
                                        << "[input.keys]\ncross = \"J\"\n";
    const Settings good = ReadSettings(folder / "good.toml");
    CHECK(good.disc == "/games/bof3");
    CHECK(good.internal_res == 2);
    CHECK((good.window_width == 960 && good.window_height == 720 && good.log_level == "warn"));
    CHECK(ReadSettings(folder / "absent.toml").disc.empty());
    CHECK(ReadSettings({}).disc.empty());

    std::ofstream(folder / "bad.toml") << "[disc]\npath = \n";
    CHECK(ReadSettings(folder / "bad.toml").disc.empty());
    CHECK(ReadTestText(folder / "bad.toml").find("schema_version = 1") != std::string::npos);

    const fs::path cached = folder / "cached.toml";
    CHECK(SaveDiscSetting(cached, "/discs/bof3"));
    CHECK(!fs::exists(fs::path(cached.string() + ".tmp")));
    CHECK(ReadSettings(cached).disc == "/discs/bof3");
    CHECK(SaveWindowSize(cached, 800, 600));
    CHECK(!fs::exists(fs::path(cached.string() + ".tmp")));
    const Settings resized = ReadSettings(cached);
    CHECK((resized.disc == "/discs/bof3" && resized.window_width == 800 &&
           resized.window_height == 600));
    CHECK(SaveDiscSetting(folder / "good.toml", "/discs/updated"));
    const Settings updated = ReadSettings(folder / "good.toml");
    CHECK((updated.disc == "/discs/updated" && updated.window_width == 960 &&
           updated.window_height == 720));
    CHECK(updated.internal_res == 2);
    Keybindings kept;
    std::string error;
    CHECK(LoadKeybindingsFile(folder / "good.toml", kept, error));
    CHECK(kept.keys[static_cast<std::size_t>(PadButton::Cross)] == std::vector<std::string>{"J"});
    CheckExtendedSettingsAndRebinds(folder / "good.toml", updated, kept);
    CheckGameplayRules(folder);
    CheckSettingsTableRoundTrip(folder);
    CheckSettingsTableDocsAndCli();
    CheckVideoSettings(folder);
    CheckFastForwardAndMessageSpeed(folder);
    CheckPackedConfigRejectsInvalidWithoutWriting(folder);
    fs::remove_all(folder);
}

void CheckAudioAndFeedbackPresets()
{
    for (int preset = static_cast<int>(AudioPreset::Vanilla);
         preset <= static_cast<int>(AudioPreset::HeadphonesNight); ++preset)
    {
        Settings s;
        ApplyAudioPreset(s, preset);
        CHECK(DetectAudioPreset(s) == preset);
    }
    Settings audio_s;
    ApplyAudioPreset(audio_s, static_cast<int>(AudioPreset::WideCinema));
    CHECK((audio_s.audio_mix_quality == 1 && audio_s.audio_voice_interpolation == 2 &&
           audio_s.audio_character == 2 && std::abs(audio_s.audio_stereo_width - 1.35F) < 0.01F));
    audio_s.audio_low_pass = true;
    CHECK(DetectAudioPreset(audio_s) == static_cast<int>(AudioPreset::Custom));
    for (int preset = static_cast<int>(FeedbackPreset::VanillaOff);
         preset <= static_cast<int>(FeedbackPreset::HapticsOnly); ++preset)
    {
        Settings s;
        ApplyFeedbackPreset(s, preset);
        CHECK(DetectFeedbackPreset(s) == preset);
    }
    Settings fb_s;
    ApplyFeedbackPreset(fb_s, static_cast<int>(FeedbackPreset::ModernImpact));
    CHECK(
        (fb_s.feedback_audio_ducking && fb_s.vibration_strength == 75 && fb_s.screen_shake == 50));
    fb_s.screen_shake = 33;
    CHECK(DetectFeedbackPreset(fb_s) == static_cast<int>(FeedbackPreset::Custom));
    ApplyVanillaSettings(fb_s);
    CHECK((!fb_s.feedback_audio_ducking && fb_s.vibration_strength == 0 && fb_s.screen_shake == 0));
}

void CheckCliOverridesAndConfigPath()
{
    const fs::path folder = fs::temp_directory_path() / "bof3-cli-overrides";
    const Options resolved_cfg = Parse({"bof3"});
    CHECK(ResolveConfigPath(resolved_cfg, folder, "bof3") == (folder / "bof3.toml"));
    Settings cli_applied;
    const Options override_opt =
        Parse({"bof3", "--fullscreen", "--set", "video.aspect=zoom_fill", "--set",
               "audio.volume=0.5", "--set", "qol.title_settings_shortcut=false"});
    std::string override_err;
    CHECK(cli_applied.title_settings_shortcut);
    CHECK(ApplyCliSettingOverrides(override_opt, cli_applied, &override_err));
    CHECK(!cli_applied.title_settings_shortcut);
    constexpr float kHalfVolume = 0.5F;
    CHECK((cli_applied.fullscreen && std::abs(cli_applied.volume - kHalfVolume) < 0.01F));
    constexpr int kCropAspectMode = 3;
    CHECK(cli_applied.aspect_mode == kCropAspectMode);
    CHECK(!ApplySettingAssignment(cli_applied, "unknown.key=1", &override_err));
    fs::create_directories(folder);
    const fs::path file = folder / "launch.toml";
    LaunchOverrides launch;
    launch.file.volume = kHalfVolume;
    CHECK(SaveSettings(file, launch.file));
    launch.launch = launch.file;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--mute-audio", "--set", "audio.volume=0.25"}),
                                   launch.launch, &override_err));
    Settings session = launch.launch;
    session.volume = 1.0F;
    CHECK(SaveSettings(file, session, &launch));
    const Settings saved = ReadSettings(file);
    CHECK((!saved.mute_output && std::abs(saved.volume - 1.0F) < 0.01F));
    fs::remove_all(folder);
    CheckAudioAndFeedbackPresets();

    const SettingSpec* smooth = FindSetting("video.pixel_art_smoothing");
    CHECK(smooth != nullptr);
    if (smooth != nullptr)
    {
        CHECK(SettingConfigSection(*smooth) == "display.rendering");
    }
    const SettingSpec* fb_preset = FindSetting("feedback.preset");
    CHECK(fb_preset != nullptr);
    if (fb_preset != nullptr)
    {
        CHECK(SettingConfigSection(*fb_preset) == "controls.options");
        CHECK(SettingConfigKey(*fb_preset) == "feedback_preset");
    }
    const SettingSpec* opening = FindSetting("display.opening_movie");
    CHECK(opening != nullptr);
    if (opening != nullptr)
    {
        CHECK(SettingConfigSection(*opening) == "display.resolution");
        CHECK(SettingConfigKey(*opening) == "opening_movie");
        Settings movie{};
        for (const auto& tier : opening->choices)
        {
            const auto assignment = std::format("display.opening_movie={}", tier.config_name);
            CHECK(ApplySettingAssignment(movie, assignment));
            CHECK(movie.opening_movie_tier == tier.value);
        }
        CHECK(ApplySettingAssignment(movie, "display.opening_movie=3"));
        CHECK(!ApplySettingAssignment(movie, "display.opening_movie=900"));
        CHECK(movie.opening_movie_tier == 3);
    }

    // Enemy Action Ticket Director: defaults, TOML round-trip, and --vanilla lock.
    Settings tickets{};
    CHECK(tickets.cheats.enemy_action_tickets == runtime::kEnemyTicketModeAuto);
    CHECK(tickets.cheats.enemy_ticket_anti_dogpile);
    CHECK(tickets.cheats.enemy_ticket_allow_examine);
    CHECK(ApplySettingAssignment(tickets, "gameplay.enemy_action_tickets=custom"));
    CHECK(ApplySettingAssignment(tickets, "gameplay.enemy_ticket_attackers=2"));
    CHECK(ApplySettingAssignment(tickets, "gameplay.enemy_ticket_aoe=0"));
    CHECK(ApplySettingAssignment(tickets, "gameplay.enemy_ticket_support=1"));
    CHECK(ApplySettingAssignment(tickets, "gameplay.enemy_ticket_defend=3"));
    CHECK(ApplySettingAssignment(tickets, "gameplay.enemy_ticket_anti_dogpile=false"));
    CHECK(ApplySettingAssignment(tickets, "gameplay.enemy_ticket_allow_examine=false"));
    const fs::path ticket_file = fs::temp_directory_path() / "bof3_enemy_tickets_roundtrip.toml";
    CHECK(SaveSettings(ticket_file, tickets));
    const Settings loaded_tickets = ReadSettings(ticket_file);
    fs::remove(ticket_file);
    CHECK((loaded_tickets.cheats.enemy_action_tickets == runtime::kEnemyTicketModeCustom &&
           loaded_tickets.cheats.enemy_ticket_attackers == 2 &&
           loaded_tickets.cheats.enemy_ticket_aoe == 0 &&
           loaded_tickets.cheats.enemy_ticket_support == 1 &&
           loaded_tickets.cheats.enemy_ticket_defend == 3 &&
           !loaded_tickets.cheats.enemy_ticket_anti_dogpile &&
           !loaded_tickets.cheats.enemy_ticket_allow_examine));
    ApplyVanillaSettings(tickets);
    CHECK(tickets.cheats.enemy_action_tickets == runtime::kEnemyTicketModeOff);

    // CLI --lang / --locale and --replay-crash parsing.
    {
        std::array<const char*, 5> argv = {"bof3", "--lang", "fr", "--replay-crash",
                                           "crash/bundle"};
        const Options parsed =
            ParseOptions(static_cast<int>(argv.size()), const_cast<char**>(argv.data()));
        CHECK(parsed.parse_error.empty());
        CHECK(parsed.lang == "fr");
        CHECK(parsed.replay_crash == fs::path("crash/bundle"));
    }
    {
        std::array<const char*, 3> argv = {"bof3", "--locale", "ja-JP"};
        const Options parsed =
            ParseOptions(static_cast<int>(argv.size()), const_cast<char**>(argv.data()));
        CHECK(parsed.parse_error.empty());
        CHECK(parsed.lang == "ja-JP");
    }
    {
        std::array<const char*, 3> argv = {"bof3", "--lang", ""};
        const Options parsed =
            ParseOptions(static_cast<int>(argv.size()), const_cast<char**>(argv.data()));
        CHECK(!parsed.parse_error.empty());
    }
}

} // namespace runtime::test
