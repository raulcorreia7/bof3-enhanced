#include "engine/settings/options.h"

#include "engine/core/clock.h"
#include "engine/core/feature_flags.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"
#include "engine/settings/settings_table.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/mod_ui.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::string_view kUntilImage = "image:";
constexpr int kDecimalBase = 10;
constexpr int kMaxSaveSlot = 15;
constexpr int kMaxShotDimension = 4096;
constexpr int kMaxDragonTier = 20;
constexpr int kFrameLimitFps165 = 165;

template <typename T>
bool ParseStrictInt(std::string_view text, T min_val, T max_val, T& out) noexcept
{
    const std::string_view trimmed = core::string::TrimAscii(text);
    if (trimmed.empty())
    {
        return false;
    }
    T parsed{};
    const auto [ptr, ec] =
        std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed, kDecimalBase);
    if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size() || parsed < min_val ||
        parsed > max_val)
    {
        return false;
    }
    out = parsed;
    return true;
}

template <typename T>
void ParseOptionInt(Options& o, std::string_view flag, std::string_view raw, T min_val, T max_val,
                    T& out)
{
    if (!ParseStrictInt(raw, min_val, max_val, out))
    {
        o.parse_error = std::format(R"(invalid value "{}" for {} (expected {}..{}))", raw, flag,
                                    min_val, max_val);
    }
}

template <bool Options::* Field>
void SetFlag(Options& options, [[maybe_unused]] std::span<const char* const> args)
{
    options.*Field = true;
}

template <std::filesystem::path Options::* Field>
void SetPath(Options& options, std::span<const char* const> args)
{
    options.*Field = args[0];
}

struct OptionSpec
{
    std::string_view name;
    std::string_view short_name;
    std::string_view usage;
    std::string_view group;
    std::string_view help;
    int arity = 0;
    void (*apply)(Options& options, std::span<const char* const> args) = nullptr;
    bool enabled = true;
};

void ApplySaveCommand(Options& o, std::string_view cmd, std::span<const char* const> a)
{
    o.save_cmd = cmd;
    o.save_mcr = a[0];
    o.save_io = a[1];
}

void SetDisc(Options& options, std::string_view path)
{
    if (path.empty())
    {
        options.parse_error = "disc path cannot be empty";
        return;
    }
    options.disc = path;
}

template <std::string Options::* Field>
void SetStreamURL(Options& options, std::span<const char* const> args)
{
    const std::string_view url = args.front();
    if (!url.starts_with("http://") && !url.starts_with("https://"))
    {
        options.parse_error = "streaming requires an http:// or https:// URL";
        return;
    }
    options.*Field = url;
}

void ApplySettingOverride(Options& options, std::span<const char* const> args)
{
    const std::string_view assignment = args[0];
    const auto eq = assignment.find('=');
    if (eq != std::string_view::npos &&
        core::string::TrimAscii(assignment.substr(0, eq)) == "disc.path")
    {
        SetDisc(options, assignment.substr(eq + 1U));
    }
    options.set_overrides.emplace_back(assignment);
}

void ApplyOpeningTierOption(Options& o, std::span<const char* const> a)
{
    const std::string_view value = a.front();
    if (value == "auto")
    {
        o.opening_tier = OpeningTier::Auto;
    }
    else if (value == "native")
    {
        o.opening_tier = OpeningTier::Native;
    }
    else if (value == "720")
    {
        o.opening_tier = OpeningTier::Small;
    }
    else if (value == "1080")
    {
        o.opening_tier = OpeningTier::Hd;
    }
    else if (value == "1440")
    {
        o.opening_tier = OpeningTier::Qhd;
    }
    else
    {
        o.parse_error = "--opening-tier expects auto, native, 720, 1080 or 1440";
        return;
    }
    o.opening_tier_given = true;
}

void ApplyRendererOption(Options& o, std::span<const char* const> a)
{
    const std::string_view mode = core::string::TrimAscii(a[0]);
    if (core::string::EqualsIgnoreCaseAscii(mode, "auto"))
    {
        o.renderer = "auto";
        return;
    }
    if (core::string::EqualsIgnoreCaseAscii(mode, "vulkan"))
    {
        o.renderer = "vulkan";
        return;
    }
    if (core::kSupportsGlesRenderer && (core::string::EqualsIgnoreCaseAscii(mode, "opengles") ||
                                        core::string::EqualsIgnoreCaseAscii(mode, "gles") ||
                                        core::string::EqualsIgnoreCaseAscii(mode, "opengl")))
    {
        o.renderer = "opengles";
        return;
    }
    if (core::string::EqualsIgnoreCaseAscii(mode, "software"))
    {
        o.renderer = "software";
        return;
    }
    o.parse_error = core::kSupportsGlesRenderer
                        ? "--renderer expects auto, vulkan, opengles, or software"
                        : "--renderer expects auto, vulkan, or software";
}

void ApplyWidescreenOption(Options& o, std::span<const char* const> a)
{
    const std::string mode = core::string::LowerAscii(core::string::TrimAscii(a[0]));
    std::string_view canonical;
    if (mode == "off" || mode == "auto")
    {
        canonical = mode;
    }
    else if (mode == "16:9" || mode == "16_9")
    {
        canonical = "16_9";
    }
    else if (mode == "16:10" || mode == "16_10")
    {
        canonical = "16_10";
    }
    else if (mode == "21:9" || mode == "21_9")
    {
        canonical = "21_9";
    }
    else if (mode == "32:9" || mode == "32_9")
    {
        canonical = "32_9";
    }
    else
    {
        o.parse_error = "--widescreen expects off, auto, 16:9, 16:10, 21:9, or 32:9";
        return;
    }
    o.set_overrides.push_back(std::format("video.widescreen={}", canonical));
}

void ApplyPresetOption(Options& o, std::span<const char* const> a)
{
    (void)ExpandPresetOverrides(a[0], o.set_overrides, o.parse_error);
}

void ApplyDifficultyOption(Options& o, std::span<const char* const> a)
{
    const std::string mode = core::string::LowerAscii(core::string::TrimAscii(a[0]));
    if (mode != "off" && mode != "balanced" && mode != "dynamic" && mode != "challenge" &&
        mode != "overdrive")
    {
        o.parse_error = "--difficulty expects off, balanced, dynamic, challenge, or overdrive";
        return;
    }
    o.set_overrides.push_back(std::format("gameplay.mode_preset={}", mode));
}

void ApplyDragonTierOption(Options& o, std::span<const char* const> a)
{
    int tier = 0;
    ParseOptionInt(o, "--dragon-tier", a[0], 0, kMaxDragonTier, tier);
    if (!o.parse_error.empty())
    {
        return;
    }
    o.set_overrides.push_back(std::format("cheats.dragon_trial={}", tier));
}

void ApplyFpsOption(Options& o, std::span<const char* const> a)
{
    const std::string val = core::string::LowerAscii(core::string::TrimAscii(a[0]));
    if (val == "uncapped")
    {
        o.frame_limit_override = core::clock::kFrameLimitUnlimited;
        o.set_overrides.emplace_back("video.frame_limit=unlimited");
        return;
    }
    if (val == "30" || val == "60" || val == "90" || val == "120" || val == "144" || val == "240")
    {
        int fps = 0;
        (void)ParseStrictInt(val, core::clock::kMinExplicitFrameLimitFps,
                             core::clock::kMaxExplicitFrameLimitFps, fps);
        o.frame_limit_override = fps;
        o.set_overrides.push_back(std::format("video.frame_limit={}", val));
        return;
    }
    if (val == "165")
    {
        o.frame_limit_override = kFrameLimitFps165;
        return;
    }
    o.parse_error = "--fps expects 30, 60, 90, 120, 144, 165, 240, or uncapped";
}

void ApplyVsyncOption(Options& o, std::span<const char* const> a)
{
    const std::string mode = core::string::LowerAscii(core::string::TrimAscii(a[0]));
    std::string_view canonical;
    if (mode == "off" || mode == "mailbox")
    {
        canonical = "off";
    }
    else if (mode == "on")
    {
        canonical = "on";
    }
    else if (mode == "adaptive")
    {
        canonical = "auto";
    }
    else
    {
        o.parse_error = "--vsync expects off, on, adaptive, or mailbox";
        return;
    }
    o.set_overrides.push_back(std::format("video.vsync={}", canonical));
}

void ApplyScaleOption(Options& o, std::span<const char* const> a)
{
    const std::string val = core::string::LowerAscii(core::string::TrimAscii(a[0]));
    unsigned res = 0U;
    if (val == "auto")
    {
        res = 0U;
    }
    else if (val == "1x")
    {
        res = 1U;
    }
    else if (val == "2x")
    {
        res = 2U;
    }
    else if (val == "3x")
    {
        res = 3U;
    }
    else if (val == "4x")
    {
        res = 4U;
    }
    else
    {
        o.parse_error = "--scale expects 1x, 2x, 3x, 4x, or auto";
        return;
    }
    o.internal_res = res;
    o.internal_res_given = true;
    o.set_overrides.push_back(std::format("video.internal_res={}", res));
}

constexpr OptionSpec kOptionSpecs[] = {
    {"", "", "[DISC]", "Play",
     "Open a .cue, .bin, .iso, extracted disc or BIN folder (default: search)", 0, nullptr},
    {"--help", "-h", "-h, --help", "Play", "Show this help", 0, SetFlag<&Options::help>},
    {"--help-all", "", "--help-all", "Play", "Show this help with the Developer options", 0,
     SetFlag<&Options::help_all>},
    {"--version", "-V", "-V, --version", "Play",
     "Print version, short commit and build type, then exit", 0, SetFlag<&Options::version>},
    {"--build-info", "", "--build-info", "Play",
     "Print version, full commit, build type, compiler and target, then exit", 0,
     SetFlag<&Options::build_info>},
    {"--doctor", "", "--doctor", "Play",
     "Print a plain-English environment and disc diagnostic report, then exit", 0,
     SetFlag<&Options::doctor>},
    {"--check-update", "", "--check-update", "Play",
     "Check for a newer release and print the result, then exit", 0,
     SetFlag<&Options::check_update>},
    {"--update-on-next-launch", "", "--update-on-next-launch", "Play",
     "Stage and verify the update now so it applies atomically on the next launch", 0,
     SetFlag<&Options::update_on_next_launch>},
    {"--force-update", "", "--force-update", "Play",
     "Re-download and verify even when already on the latest version", 0,
     SetFlag<&Options::force_update>},
    {"--update-channel", "", "--update-channel=CH", "Play",
     "Select update channel for this run: stable, beta, or dev", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string ch = core::string::LowerAscii(core::string::TrimAscii(a[0]));
         if (ch != "stable" && ch != "beta" && ch != "dev")
         {
             o.parse_error = "--update-channel must be one of: stable, beta, dev";
             return;
         }
         o.update_channel = ch;
     }},
    {"--save-upload", "", "--save-upload MCR ENDPOINT", "Play",
     "Explicitly publish share text to a paste endpoint", 2,
     [](Options& o, std::span<const char* const> a) { ApplySaveCommand(o, "upload", a); }},
    {"--save-export", "", "--save-export MCR FILE", "Play",
     "Export a save. Use - for share text on stdout", 2,
     [](Options& o, std::span<const char* const> a) { ApplySaveCommand(o, "export", a); }},
    {"--save-import", "", "--save-import MCR FILE", "Play",
     "Import a save file, share string or paste URL", 2,
     [](Options& o, std::span<const char* const> a) { ApplySaveCommand(o, "import", a); }},
    {"--slot", "", "--slot N", "Play",
     "Memory card slot for --save-export / --save-import (default: 0 auto-picks)", 1,
     [](Options& o, std::span<const char* const> a)
     { ParseOptionInt(o, "--slot", a[0], 0, kMaxSaveSlot, o.save_slot); }},
    {"--format", "", "--format FMT", "Play",
     "Format for --save-export / --save-import (toml, json, card, cards, slot or state)", 1,
     [](Options& o, std::span<const char* const> a) { o.save_format = a[0]; }},
    {"--hot-reload", "", "--hot-reload", "Developer",
     "Watch game modules, UI, mods and shader overrides", 0, SetFlag<&Options::hot_reload>},
    {"--watch-mods", "", "--watch-mods", "Developer",
     "Reload script edits under --mods-dir every 60 VBlanks", 0, SetFlag<&Options::watch_mods>,
     core::kModManagerEnabled},
    {"--unrestricted-mods", "", "--unrestricted-mods", "Developer",
     "Grant script mods full unrestricted access outside --vanilla/Hardcore (UNTRUSTED CODE)", 0,
     SetFlag<&Options::unrestricted_mods>, core::kModManagerEnabled},
    {"--mods-dir", "", "--mods-dir DIR", "Play",
     "Find selectable ZIP pack mods here for this run (default: mods beside the executable)", 1,
     SetPath<&Options::mods_dir>, core::kModManagerEnabled},
    {"--mod", "", "--mod ID", "Play",
     "Enable a trusted mod by ID for this run (repeatable, replaces the saved selection)", 1,
     [](Options& o, std::span<const char* const> a) { o.mod_ids.emplace_back(a[0]); },
     core::kModManagerEnabled},
    {"--mod-source", "", "--mod-source URL", "Play",
     "Also read a mod catalog from this HTTPS URL (repeatable; verified packs only)", 1,
     [](Options& o, std::span<const char* const> a) { o.mod_sources.emplace_back(a[0]); },
     core::kModManagerEnabled},
    {"--dump-textures", "", "--dump-textures DIR", "Developer",
     "Capture decoded textures on 4x cache misses in a fresh directory", 1,
     SetPath<&Options::texture_dump>, core::kPk4Enabled && core::kTexturePackEnabled},
    {"--disc-url", "", "--disc-url URL", "Play",
     "Stream a server disc or .bin/.iso via HTTP Range (optional --disc fallback)", 1,
     SetStreamURL<&Options::disc_url>},
    {"--vfs-url", "", "--vfs-url URL", "Play", "Stream indexed asset overrides from an HTTP server",
     1, SetStreamURL<&Options::vfs_url>},
    {"--asset-pack", "", "--asset-pack PATH", "Play",
     "Apply verified local replacements from a ZIP pack or folder", 1,
     SetPath<&Options::asset_pack>, core::kPk4Enabled},
    {"--opening-tier", "", "--opening-tier auto|native|720|1080|1440", "Play",
     "Select the opening movie resolution for this run", 1, ApplyOpeningTierOption,
     core::kPk4Enabled},
    {"--pack", "", "--pack PATH", "Settings",
     "Mount a read-only ZIP or folder for pack:NAME paths (repeatable, later packs win)", 1,
     [](Options& o, std::span<const char* const> a) { o.packs.emplace_back(a[0]); },
     core::kPk4Enabled},
    {"--config", "", "--config FILE", "Settings",
     "Read this settings file (default: <name>.toml in your user folder)", 1,
     SetPath<&Options::config>},
    {"--save-dir", "", "--save-dir DIR", "Settings",
     "Store memory cards in DIR (wins over BOF3_SAVE_DIR; works with --vanilla)", 1,
     SetPath<&Options::save_dir>},
    {"--widescreen", "", "--widescreen off|auto|16:9|16:10|21:9|32:9", "Settings",
     "Select widescreen viewport mode for this run", 1, ApplyWidescreenOption},
    {"--preset", "", "--preset vanilla|enhanced|smooth|steam-deck|diorama|modern-hd", "Settings",
     "Select visual look preset for this run", 1, ApplyPresetOption},
    {"--difficulty", "", "--difficulty off|balanced|dynamic|challenge|overdrive", "Settings",
     "Select gameplay difficulty preset for this run", 1, ApplyDifficultyOption},
    {"--dragon-tier", "", "--dragon-tier 0..20", "Settings",
     "Set Dragon Trial difficulty tier (0 off, 1..20)", 1, ApplyDragonTierOption},
    {"--fps", "", "--fps 30|60|90|120|144|165|240|uncapped", "Settings",
     "Set frame rate limit for this run", 1, ApplyFpsOption},
    {"--vsync", "", "--vsync off|on|adaptive|mailbox", "Settings",
     "Set vertical sync mode for this run", 1, ApplyVsyncOption},
    {"--scale", "", "--scale 1x|2x|3x|4x|auto", "Settings",
     "Set internal 3D render scale for this run", 1, ApplyScaleOption},
    {"--mute", "", "--mute", "Settings", "Mute game audio output for this run", 0,
     [](Options& o, std::span<const char* const>)
     {
         o.mute_audio = true;
         o.set_overrides.emplace_back("audio.mute_output=true");
     }},
    {"--set", "", "--set KEY=VALUE", "Settings",
     "Override any setting key for this run (e.g. --set video.aspect=zoom_fill)", 1,
     ApplySettingOverride},
    {"--fullscreen", "", "--fullscreen", "Settings", "Start in borderless fullscreen", 0,
     [](Options& o, std::span<const char* const>) { o.fullscreen_override = true; }},
    {"--windowed", "", "--windowed", "Settings", "Start in a window", 0,
     [](Options& o, std::span<const char* const>) { o.fullscreen_override = false; }},
    {"--verbose", "-v", "-v, --verbose", "Settings",
     "Log one level more; -q, --quiet logs one level less", 0,
     [](Options& o, std::span<const char* const>) { ++o.verbosity; }},
    {"--quiet", "-q", "", "Settings", "", 0,
     [](Options& o, std::span<const char* const>) { --o.verbosity; }},
    {"--log-file", "", "--log-file FILE", "Settings",
     "Write the log here (default: <name>.log beside the binary; rotated to <name>.previous.log)",
     1, SetPath<&Options::log_file>},
    {"--lang", "--locale", "--lang TAG", "Settings",
     "Set the active UI localization locale tag (e.g. en, fr, ja)", 1,
     [](Options& o, std::span<const char* const> a)
     {
         if (std::string_view(a[0]).empty())
         {
             o.parse_error = "--lang requires a non-empty locale tag";
             return;
         }
         o.lang = a[0];
     }},
    {"--vanilla", "", "--vanilla", "Settings",
     "Play the console as it was: ignore the settings file, cheats, fast-forward, rewind, the "
     "intro fade and suspend states, and keep memory cards in memory unless --save-dir or "
     "BOF3_SAVE_DIR names a folder. Switches after it still apply",
     0, SetFlag<&Options::vanilla>},
    {"--safe-mode", "", "--safe-mode", "Settings",
     "Start with conservative renderer and post-FX defaults without modifying the saved config", 0,
     SetFlag<&Options::safe_mode>},
    {"--game-module", "", "--game-module PATH", "Developer",
     "Load a custom GameModule shared library (.so/.dll) instead of default game.so", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string_view path = a[0];
         if (path.empty())
         {
             o.parse_error = "--game-module requires a non-empty path";
             return;
         }
         o.game_module = path;
     }},
    {"--allow-native-mods", "", "--allow-native-mods", "Developer",
     "Allow loading native binary plugins declared in mod.toml [native] (UNTRUSTED CODE)", 0,
     SetFlag<&Options::allow_native_mods>},
    {"--headless", "", "--headless", "Developer",
     "Run without a window or sound, at 1x (default: off)", 0, SetFlag<&Options::headless>},
    {"--offscreen", "", "--offscreen", "Developer",
     "Use the SDL offscreen video driver (silent, no visible window)", 0,
     SetFlag<&Options::offscreen>},
    {"--unthrottled", "", "--unthrottled", "Developer",
     "Run windowed simulation uncapped without 60 Hz frame pacing", 0,
     SetFlag<&Options::unthrottled>},
    {"--ui-open", "", "--ui-open NAME", "Developer",
     "Draw an overlay surface over gameplay (menu, mods, saves, radial, console, toast)", 1,
     [](Options& o, std::span<const char* const> a) { o.ui_open = a[0]; }},
    {"--open-menu", "", "--open-menu TAB", "Settings",
     "Open the overlay menu directly on launch (settings, mods, or saves)", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string_view tab = a[0];
         if (tab == "settings" || tab == "mods" || tab == "saves")
         {
             o.open_menu = std::string(tab);
         }
         else
         {
             o.parse_error = "--open-menu expects settings, mods, or saves";
         }
     }},
    {"--renderer", "", "--renderer MODE", "Settings",
     core::kSupportsGlesRenderer ? "Select renderer backend (auto, vulkan, opengles, or software)"
                                 : "Select renderer backend (auto, vulkan, or software)",
     1, ApplyRendererOption},
    {"--turbo", "", "--turbo N", "Developer",
     "Step N VBlanks per tick (1..100) with the sound sped up to match; ignored with --vanilla", 1,
     [](Options& o, std::span<const char* const> a)
     { ParseOptionInt(o, "--turbo", a[0], 0U, kMaxFastForwardSpeed, o.turbo); }},
    {"--frames", "", "--frames N", "Developer", "Stop after N VBlanks (default: run until closed)",
     1,
     [](Options& o, std::span<const char* const> a)
     {
         ParseOptionInt<std::int64_t>(o, "--frames", a[0], 0,
                                      std::numeric_limits<std::int64_t>::max(), o.frames);
     }},
    {"--until", "", "--until image:NAME", "Developer", "Stop when that program image loads", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string_view sv = a[0];
         if (!sv.starts_with(kUntilImage) || sv.size() <= kUntilImage.size())
         {
             o.parse_error = "--until expects image:NAME";
             return;
         }
         o.until_image = sv.substr(kUntilImage.size());
     }},
    {"--seed", "", "--seed SEED", "Developer", "Press random buttons from this seed", 1,
     [](Options& o, std::span<const char* const> a)
     {
         ParseOptionInt<std::uint32_t>(o, "--seed", a[0], 0U,
                                       std::numeric_limits<std::uint32_t>::max(), o.soak_seed);
     }},
    {"--input", "", "--input FILE", "Developer",
     "Play the route FILE (press, hold, wait statements; see docs/routes.md)", 1,
     SetPath<&Options::input_script>},
    {"--dev-script", "", "--dev-script FILE", "Developer",
     "Run scripted dev console commands from FILE (supports wait <VBlanks>)", 1,
     SetPath<&Options::dev_script>},
    {"--dev-cmd", "", "--dev-cmd CMD", "Developer",
     "Queue a single dev console command to execute at startup (repeatable)", 1,
     [](Options& o, std::span<const char* const> a) { o.dev_cmds.emplace_back(a[0]); }},
    {"--dev-ipc", "", "--dev-ipc", "Developer",
     "Accept NDJSON dev console commands on stdin and emit NDJSON replies on stdout", 0,
     [](Options& o, std::span<const char* const>) { o.dev_ipc = true; }},
    {"--dev-report", "", "--dev-report FILE", "Developer",
     "Write a structured JSON execution report of dev script/cmd/ipc commands to FILE", 1,
     SetPath<&Options::dev_report>},
    {"--shot", "", "--shot V[,V...]", "Developer",
     "Save a screenshot at these VBlanks; V may be START..END[:STEP], image:NAME+N, or display:K+N",
     1,
     [](Options& o, std::span<const char* const> a)
     {
         auto anchors = core::clock::ParseAnchorListStrict(a[0]);
         if (!anchors)
         {
             o.parse_error = std::format(R"(invalid anchor list "{}" for --shot)", a[0]);
             return;
         }
         o.shots = std::move(*anchors);
     }},
    {"--shot-present", "", "--shot-present WIDTHxHEIGHT", "Developer",
     "Filter --shot or every --offscreen frame at 1..4096 pixels per axis", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string_view value = a[0];
         const auto sep = value.find('x');
         ShotPresentSize size;
         if (sep == std::string_view::npos ||
             !ParseStrictInt(value.substr(0, sep), 1, kMaxShotDimension, size.width) ||
             !ParseStrictInt(value.substr(sep + 1), 1, kMaxShotDimension, size.height))
         {
             o.parse_error = std::format(
                 R"(invalid value "{}" for --shot-present (expected WIDTHxHEIGHT, 1..{} per axis))",
                 value, kMaxShotDimension);
             return;
         }
         o.shot_present = size;
     }},
    {"--vram-dump", "", "--vram-dump", "Developer", "Save the whole VRAM as a PNG at the end", 0,
     SetFlag<&Options::vram_dump>},
    {"--dump-vram", "", "--dump-vram V[,V...] FILE", "Developer",
     "Write the VRAM at these VBlanks (as --shot; {} in FILE becomes each V), then exit", 2,
     [](Options& o, std::span<const char* const> a)
     {
         auto anchors = core::clock::ParseAnchorListStrict(a[0]);
         if (!anchors)
         {
             o.parse_error = std::format(R"(invalid anchor list "{}" for --dump-vram)", a[0]);
             return;
         }
         o.dump_at = std::move(*anchors);
         o.dump_path = a[1];
     }},
    {"--out", "", "--out DIR", "Developer", "Folder for screenshots and the report", 1,
     SetPath<&Options::out_dir>},
    {"--audio-out", "", "--audio-out FILE", "Developer",
     "Write the game's sound to this WAV, in step with the VBlanks, instead of a sound device", 1,
     SetPath<&Options::audio_out>},
    {"--spu-log", "", "--spu-log FILE", "Developer",
     "Write every SPU register write as VBLANK OFFSET VALUE lines (hex), for comparing sound", 1,
     SetPath<&Options::spu_log>},
    {"--digest-log", "", "--digest-log FILE", "Developer",
     "Write per-VBlank 64-bit state digests (RAM, scratchpad, VRAM, SPU RAM, audio PCM) and the "
     "display-enable bit as TSV",
     1, SetPath<&Options::digest_log>},
    {"--export-text", "", "--export-text DIR", "Developer",
     "Export disc text to a new directory of translator TOML files", 1,
     SetPath<&Options::export_text>},
    {"--report", "", "--report FILE", "Developer", "Write a JSON summary of the run", 1,
     SetPath<&Options::report>},
    {"--crash-dir", "", "--crash-dir DIR", "Developer", "Folder for flight-recorder crash bundles",
     1, SetPath<&Options::crash_dir>},
    {"--decode-crash", "", "--decode-crash PATH", "Developer",
     "Decode a crash bundle or backtrace.txt using symbols", 1, SetPath<&Options::decode_crash>},
    {"--replay-crash", "", "--replay-crash PATH", "Developer",
     "Decode and verify a flight-recorder crash bundle headlessly", 1,
     SetPath<&Options::replay_crash>},
    {"--record-input", "", "--record-input FILE", "Developer",
     "Save the session's VBlank pad input script on clean exit", 1,
     SetPath<&Options::record_input>},
    {"--load-snapshot", "", "--load-snapshot FILE", "Developer",
     "Restore a snapshot file right after boot", 1, SetPath<&Options::load_snapshot>},
    {"--save-snapshot", "", "--save-snapshot FILE", "Developer",
     "Write a snapshot file on clean exit", 1, SetPath<&Options::save_snapshot>},
    {"--sim-setup", "", "--sim-setup FILE", "Developer",
     "Apply a TOML simulation setup file after boot (non-Release builds only)", 1,
     SetPath<&Options::sim_setup>},
    {"--hang-timeout", "", "--hang-timeout N", "Developer",
     "Seconds without a VBlank before dumping a hang bundle (default: 20, 0 disables)", 1,
     [](Options& o, std::span<const char* const> a)
     {
         ParseOptionInt<int>(o, "--hang-timeout", a[0], 0, std::numeric_limits<int>::max(),
                             o.hang_timeout);
     }},
    {"--list-missing", "", "--list-missing", "Developer",
     "List game functions with no native code, then exit", 0, SetFlag<&Options::list_missing>},
    {"--load-only", "", "--load-only", "Developer", "Stop after loading the executable", 0,
     SetFlag<&Options::load_only>},
    {"--shader-dir", "", "--shader-dir DIR", "Developer",
     "Load shader overrides from DIR (wins over BOF3_SHADER_DIR)", 1,
     SetPath<&Options::shader_dir>},
    {"--update-dir", "", "--update-dir DIR", "Developer",
     "Override update staging/temp directory (wins over BOF3_UPDATE_DIR)", 1,
     SetPath<&Options::update_dir>},
    {"--replay-config-dir", "", "--replay-config-dir DIR", "Developer",
     "Override headless replay settings directory (wins over BOF3_REPLAY_CONFIG_DIR)", 1,
     SetPath<&Options::replay_config_dir>},
    {"--trace-file", "", "--trace-file PATH", "Developer",
     "Write monotonic TSV trace events to PATH (wins over CORE_TRACE)", 1,
     SetPath<&Options::trace_file>},
    {"--frametime-log", "", "--frametime-log PATH", "Developer",
     "Write per-frame timing CSV to PATH (wins over CORE_FRAMETIME_LOG)", 1,
     SetPath<&Options::frametime_log>},
    {"--gpu-debug", "", "--gpu-debug", "Developer", "Enable GPU API validation and debug layers", 0,
     SetFlag<&Options::gpu_debug>},
};

const OptionSpec* FindOption(std::string_view arg)
{
    for (const OptionSpec& spec : kOptionSpecs)
    {
        if (!spec.enabled)
        {
            continue;
        }
        if ((!spec.name.empty() && spec.name == arg) ||
            (!spec.short_name.empty() && spec.short_name == arg))
        {
            return &spec;
        }
    }
    return nullptr;
}

std::size_t EditDistance(std::string_view a, std::string_view b)
{
    std::vector<std::size_t> dp(b.size() + 1U);
    for (std::size_t j = 0U; j <= b.size(); ++j)
    {
        dp[j] = j;
    }
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        std::size_t prev = dp[0U];
        dp[0U] = i + 1U;
        for (std::size_t j = 0U; j < b.size(); ++j)
        {
            const std::size_t next = dp[j + 1U];
            const std::size_t cost = a[i] == b[j] ? 0U : 1U;
            dp[j + 1U] = std::min({next + 1U, dp[j] + 1U, prev + cost});
            prev = next;
        }
    }
    return dp[b.size()];
}

void ConsiderNearestFlag(std::string_view target, std::string_view candidate,
                         std::size_t& best_dist, std::string_view& best_flag)
{
    if (candidate.empty())
    {
        return;
    }
    const std::size_t dist = EditDistance(target, candidate);
    if (dist < best_dist)
    {
        best_dist = dist;
        best_flag = candidate;
    }
}

std::string FormatUnknownOptionError(std::string_view flag)
{
    constexpr std::size_t kMinNearestThreshold = 3U;
    const std::size_t max_dist = std::max(kMinNearestThreshold, flag.size() / 2U);
    std::size_t best_dist = max_dist + 1U;
    std::string_view best_flag;
    for (const OptionSpec& spec : kOptionSpecs)
    {
        if (!spec.enabled)
        {
            continue;
        }
        ConsiderNearestFlag(flag, spec.name, best_dist, best_flag);
        ConsiderNearestFlag(flag, spec.short_name, best_dist, best_flag);
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        ConsiderNearestFlag(flag, spec.cli_flag, best_dist, best_flag);
    }
    if (!best_flag.empty())
    {
        return std::format(R"(unknown option "{}"; did you mean "{}"?)", flag, best_flag);
    }
    return std::format(R"(unknown option "{}"; try --help)", flag);
}

struct SettingOptionBinding
{
    std::string_view id;
    void (*sync)(Options&, std::string_view);
};

constexpr SettingOptionBinding kSettingOptionBindings[] = {
    {"disc.path", SetDisc},
    {"log.level", [](Options& o, std::string_view sv) { o.log_level = sv; }},
    {"log.channels",
     [](Options& o, std::string_view sv)
     {
         if (!o.log_channels.empty())
         {
             o.log_channels += ',';
         }
         o.log_channels += sv;
     }},
    {"video.internal_res",
     [](Options& o, std::string_view sv)
     {
         unsigned res = 0U;
         if (!ParseStrictInt(sv, 0U, kMaxInternalResSetting, res))
         {
             o.parse_error =
                 std::format(R"(invalid value "{}" for --internal-res (expected 0..{}))", sv,
                             kMaxInternalResSetting);
             return;
         }
         o.internal_res = res;
         o.internal_res_given = true;
     }},
    {"audio.mute_output",
     [](Options& o, std::string_view sv) { o.mute_audio = ParseBoolText(sv).value_or(true); }},
    {"qol.fast_cd_load",
     [](Options& o, std::string_view sv) { o.fast_cd_load = ParseBoolText(sv).value_or(true); }},
    {"gameplay.developer_mode",
     [](Options& o, std::string_view sv) { o.dev_mode = ParseBoolText(sv).value_or(true); }},
};

void SyncSettingOptionFields(Options& o, const SettingSpec& spec, const char* value)
{
    const std::string_view sv(value);
    for (const SettingOptionBinding& binding : kSettingOptionBindings)
    {
        if (binding.id == spec.id)
        {
            binding.sync(o, sv);
            break;
        }
    }
    if (spec.id != "log.channels")
    {
        o.set_overrides.push_back(std::format("{}={}", spec.id, sv));
    }
}

void ApplyDefaults(Options& options)
{
    if ((!options.dump_at.empty() || (options.headless && !options.shot_present)) &&
        !options.internal_res_given)
    {
        options.internal_res = 1;
    }
    if (options.headless && options.out_dir.empty())
    {
        options.out_dir = "build/observe/run";
    }
    if (options.report.empty() && !options.out_dir.empty())
    {
        options.report = options.out_dir / "report.json";
    }
}

std::string FormatHelpLine(std::string_view text, std::string_view config_name)
{
    std::string out(text);
    constexpr std::string_view kPlaceholder = "<name>";
    for (std::size_t pos = out.find(kPlaceholder); pos != std::string::npos;
         pos = out.find(kPlaceholder, pos + config_name.size()))
    {
        out.replace(pos, kPlaceholder.size(), config_name);
    }
    return out;
}

void AppendHelpGroup(std::string& text, std::string_view group, std::string_view config_name)
{
    text += "\n" + std::string(group) + ":\n";
    for (const OptionSpec& spec : kOptionSpecs)
    {
        if (spec.enabled && spec.group == group && !spec.usage.empty())
        {
            text +=
                std::format("  {}\n      {}\n", spec.usage, FormatHelpLine(spec.help, config_name));
        }
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!spec.cli_flag.empty() && spec.cli_group == group)
        {
            text += std::format("  {}\n      {}\n", spec.cli_usage,
                                FormatHelpLine(spec.help, config_name));
        }
    }
}

}

std::string HelpText(bool all, const runtime::Game& game, std::string_view command)
{
    if (command.empty())
    {
        command = game.config_name;
    }
    std::string text =
        std::format("Usage: {} [options] [DISC]\n\n{} ({}).\n", command, game.title, game.region);
    for (const std::string_view group : {"Play", "Settings", "Developer"})
    {
        if (group == "Developer" && !all)
        {
            continue;
        }
        AppendHelpGroup(text, group, game.config_name);
    }
    text += std::format("\nExamples:\n  {} \"{} ({}).cue\"\n  {} ~/games/{}-files\n", command,
                        game.title, game.region, command, game.config_name);
    return text;
}

namespace
{
bool ApplyOptionSpecSwitch(const OptionSpec& spec, std::string_view flag,
                           std::optional<std::string> inline_val, int& idx, int argc, char** argv,
                           Options& options)
{
    if (inline_val.has_value())
    {
        if (spec.arity != 1)
        {
            options.parse_error = std::format("option \"{}\" does not take a value", flag);
            return false;
        }
        const char* val_ptr = inline_val->c_str();
        spec.apply(options, std::span<const char* const>(&val_ptr, 1U));
        return options.parse_error.empty();
    }
    if (idx + spec.arity >= argc)
    {
        options.parse_error = std::format("option \"{}\" requires an argument", flag);
        return false;
    }
    if (spec.apply != nullptr)
    {
        spec.apply(options, std::span<const char* const>(argv + idx + 1,
                                                         static_cast<std::size_t>(spec.arity)));
    }
    idx += spec.arity;
    return options.parse_error.empty();
}

bool ApplySettingCliSwitch(const SettingSpec& spec, std::string_view flag,
                           std::optional<std::string> inline_val, int& idx, int argc, char** argv,
                           Options& options)
{
    if (spec.type == SettingType::Bool)
    {
        const char* raw = inline_val.has_value() ? inline_val->c_str() : "true";
        if (!ParseBoolText(raw).has_value())
        {
            options.parse_error = std::format(R"(invalid boolean "{}" for "{}")", raw, flag);
            return false;
        }
        SyncSettingOptionFields(options, spec, raw);
        return options.parse_error.empty();
    }
    if (inline_val.has_value())
    {
        SyncSettingOptionFields(options, spec, inline_val->c_str());
        return options.parse_error.empty();
    }
    if (idx + 1 >= argc)
    {
        options.parse_error = std::format("option \"{}\" requires an argument", flag);
        return false;
    }
    SyncSettingOptionFields(options, spec, argv[++idx]);
    return options.parse_error.empty();
}

bool ParseSingleArg(int& idx, int argc, char** argv, Options& options)
{
    const std::string_view arg = argv[idx];
    std::string_view flag = arg;
    std::optional<std::string> inline_val;
    if (arg.starts_with("--"))
    {
        if (const std::size_t eq = arg.find('='); eq != std::string_view::npos)
        {
            flag = arg.substr(0U, eq);
            inline_val = std::string(arg.substr(eq + 1U));
        }
    }
    if (const OptionSpec* spec = FindOption(flag))
    {
        return ApplyOptionSpecSwitch(*spec, flag, std::move(inline_val), idx, argc, argv, options);
    }
    if (const SettingSpec* setting = FindSettingByCliFlag(flag))
    {
        return ApplySettingCliSwitch(*setting, flag, std::move(inline_val), idx, argc, argv,
                                     options);
    }
    if (arg.starts_with('-'))
    {
        options.parse_error = FormatUnknownOptionError(flag);
        return false;
    }
    SetDisc(options, arg);
    return true;
}
}

#ifdef ENHANCED_PK4
namespace
{
PackLoaderFn s_pack_loader = nullptr;
} // namespace

void SetPackLoader(PackLoaderFn fn) noexcept
{
    s_pack_loader = fn;
}

void LoadPacks(Options& options)
{
    if (s_pack_loader != nullptr)
    {
        s_pack_loader(options);
    }
    else
    {
        options.parse_error = "pack loading is unavailable in this build";
    }
}
#endif

Options ParseOptions(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
    {
        if (!ParseSingleArg(i, argc, argv, options))
        {
            break;
        }
    }
    ApplyDefaults(options);
    if (options.parse_error.empty() && options.shot_present && options.shots.empty() &&
        !(options.offscreen && !options.headless))
    {
        options.parse_error = "--shot-present requires --shot or --offscreen";
    }
    if (!options.parse_error.empty() || options.vanilla)
    {
        return options;
    }
#ifdef ENHANCED_PK4
    if (!options.packs.empty())
    {
        LoadPacks(options);
        return options;
    }
#endif
    if (options.config.string().starts_with("pack:"))
    {
        options.parse_error = "a pack: path requires --pack PATH in a pack-enabled build";
    }
    return options;
}

std::optional<bool> ParseBoolText(std::string_view text)
{
    const std::string lower = core::string::LowerAscii(core::string::TrimAscii(text));
    if (lower == "true" || lower == "1" || lower == "yes" || lower == "on")
    {
        return true;
    }
    if (lower == "false" || lower == "0" || lower == "no" || lower == "off")
    {
        return false;
    }
    return std::nullopt;
}

bool ExpandPresetOverrides(std::string_view preset_name, std::vector<std::string>& out_assignments,
                           std::string& error_out)
{
    const std::string preset = core::string::LowerAscii(core::string::TrimAscii(preset_name));
    std::string_view canonical;
    if (preset == "vanilla" || preset == "enhanced" || preset == "smooth")
    {
        canonical = preset;
    }
    else if (preset == "steam-deck" || preset == "steam_deck")
    {
        canonical = "steam_deck";
    }
    else if (preset == "modern-hd" || preset == "modern_hd")
    {
        canonical = "modern_hd";
    }
    else if (preset == "diorama")
    {
        out_assignments.emplace_back("video.look_preset=modern_hd");
        out_assignments.emplace_back("video.scene_preset=diorama");
        error_out.clear();
        return true;
    }
    else
    {
        error_out = "--preset expects vanilla, enhanced, smooth, steam-deck, diorama, or modern-hd";
        return false;
    }
    out_assignments.push_back(std::format("video.look_preset={}", canonical));
    error_out.clear();
    return true;
}

std::filesystem::path ResolveConfigPath(const Options& options,
                                        const std::filesystem::path& settings_dir,
                                        std::string_view config_name)
{
    if (options.config.string().starts_with("pack:"))
    {
        return {};
    }
    if (!options.config.empty())
    {
        return options.config;
    }
    if (settings_dir.empty() || config_name.empty())
    {
        return {};
    }
    if (config_name.ends_with(".toml"))
    {
        return settings_dir / config_name;
    }
    return settings_dir / std::format("{}.toml", config_name);
}

unsigned EffectiveInternalRes(const Options& options, const Settings& settings)
{
    if (options.internal_res_given)
    {
        return options.internal_res;
    }

    const bool internal_frame = options.headless && !options.shot_present;
    return !options.dump_at.empty() || internal_frame ? 1U : settings.internal_res;
}

bool EffectiveFastCdLoad(const Options& options, const Settings& settings) noexcept
{
    return options.fast_cd_load || settings.fast_cd_load || settings.loading_turbo;
}

std::vector<std::filesystem::path> DiscCandidates(const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir)
{
    return {exe_dir, current_dir, settings.disc};
}

#if CORE_COMPILER_GCC || CORE_COMPILER_CLANG
  #define MOD_UI_EXPORT CORE_EXPORT __attribute__((used))
#else
  #define MOD_UI_EXPORT CORE_EXPORT
#endif

MOD_UI_EXPORT ModUiOps& ActiveModUiOps() noexcept
{
    static ModUiOps s_ops{};
    return s_ops;
}

}
