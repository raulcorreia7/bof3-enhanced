#include "base/math.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"

#include <array>
#include <cstdint>
#include <span>

namespace engine::settings_detail
{
namespace
{

int GetLinearFilterInt(const Settings& s)
{
    return s.linear_filter ? 1 : 0;
}

void SetLinearFilterInt(Settings& s, int v)
{
    s.linear_filter = (v != 0);
}

int NormalizeInternalRes(std::int64_t raw)
{
    return static_cast<int>(
        core::Clamp<std::int64_t>(raw, 0, static_cast<std::int64_t>(kMaxInternalResSetting)));
}

int NormalizeHudMode(std::int64_t raw)
{
    constexpr std::int64_t kMaxMetricsHudMode = 2;
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kMaxMetricsHudMode));
}

constexpr std::array<ChoiceOption, 9> kInternalResChoices = {{
    {"0", "Auto (Native)", 0},
    {"1", "1x (240p)", 1},
    {"2", "2x (480p)", 2},
    {"3", "3x (720p)", 3},
    {"4", "4x (960p)", 4},
    {"5", "5x (1200p)", 5},
    {"6", "6x (1440p)", 6},
    {"7", "7x (1680p)", 7},
    {"8", "8x (1920p)", 8},
}};

constexpr std::array<ChoiceOption, 5> kAspectChoices = {{
    {"console", "Original", 4},
    {"display", "Native", 0},
    {"integer", "Integer", 1},
    {"fill", "Stretch", 2},
    {"crop_16_9", "16:9 Crop", 3},
}};

constexpr std::array<ChoiceOption, 6> kWidescreenChoices = {{
    {"off", "Off", 0},
    {"auto", "Automatic", 4},
    {"16_10", "16:10", 1},
    {"16_9", "16:9", 2},
    {"18_9", "18:9", 5},
    {"21_9", "21:9", 3},
}};

constexpr std::array<ChoiceOption, 2> kFilterChoices = {{
    {"nearest", "Nearest", 0},
    {"bilinear", "Bilinear", 1},
}};

constexpr std::array<ChoiceOption, 12> kLookPresetChoices = {{
    {"faithful", "Vanilla", static_cast<int>(LookPreset::Faithful)},
    {"vanilla_plus", "Vanilla+", static_cast<int>(LookPreset::VanillaPlus)},
    {"recommended", "Enhanced", static_cast<int>(LookPreset::Recommended)},
    {"performance", "Performance", static_cast<int>(LookPreset::Performance)},
    {"steam_deck", "Steam Deck", static_cast<int>(LookPreset::SteamDeck)},
    {"hd_light", "HD Light", static_cast<int>(LookPreset::HdLight)},
    {"modern_hd", "Modern HD", static_cast<int>(LookPreset::ModernHd)},
    {"glow_hd", "Glow HD", static_cast<int>(LookPreset::GlowHd)},
    {"crisp", "Crisp", static_cast<int>(LookPreset::Crisp)},
    {"smooth", "Smooth", static_cast<int>(LookPreset::Smooth)},
    {"crt", "CRT", static_cast<int>(LookPreset::Crt)},
    {"custom", "Custom", static_cast<int>(LookPreset::Custom)},
}};

int GetLookPresetField(const Settings& s)
{
    return DetectLookPreset(s);
}

void SetLookPresetField(Settings& s, int v)
{
    ApplyLookPreset(s, v);
}

constexpr std::array<ChoiceOption, 8> kOutputFilterChoices = {{
    {"sharp_bilinear", "Sharp Bilinear", 0},
    {"nearest", "Nearest", 1},
    {"bilinear", "Bilinear", 2},
    {"bicubic", "Bicubic", 3},
    {"pixel_art_aa", "Pixel Art AA", 4},
    {"lanczos", "Lanczos", 5},
    {"cas", "Sharpen (CAS)", 6},
    {"fsr1", "AMD FSR 1", 7},
}};

constexpr std::array<ChoiceOption, 4> kTexFilterChoices = {{
    {"nearest", "Nearest", 0},
    {"bilinear", "Bilinear", 1},
    {"sharp_bilinear", "Sharp Bilinear", 2},
    {"pixel_art_aa", "Pixel Art AA", 3},
}};

constexpr std::array<ChoiceOption, 5> kTexScaleChoices = {{
    {"off", "Off", 0},
    {"2x", "2x", 2},
    {"4x", "4x", 4},
    {"8x", "8x", 8},
    {"16x", "16x", 16},
}};

constexpr std::array<ChoiceOption, 6> kTexScaleAlgoChoices = {{
    {"xbrz", "xBRZ", 0},
    {"mmpx", "MMPX (Pixel Art)", 1},
    {"scalefx", "ScaleFX", 2},
    {"hqx", "hqx", 3},
    {"omniscale", "OmniScale", 4},
    {"adaptive", "Adaptive", 5},
}};

constexpr std::array<ChoiceOption, 4> kAaModeChoices = {{
    {"off", "Off", 0},
    {"msaa_2x", "MSAA 2x", 1},
    {"msaa_4x", "MSAA 4x", 2},
    {"ssaa_2x", "SSAA 2x", 3},
}};

constexpr std::array<ChoiceOption, 3> kPostAaChoices = {{
    {"off", "Off", 0},
    {"smaa", "SMAA", 2},
    {"fxaa", "FXAA", 1},
}};

constexpr std::array<ChoiceOption, 3> kMetricsHudChoices = {{
    {"0", "Off", 0},
    {"1", "Simple", 1},
    {"2", "Detailed", 2},
}};

constexpr auto kDisplaySettings = std::to_array<SettingSpec>({
    {
        .id = "disc.path",
        .type = SettingType::Path,
        .section = "disc",
        .key = "path",
        .cli_flag = "--disc",
        .cli_usage = "--disc PATH",
        .cli_group = "Play",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "The same, as a switch",
        .get_string = &GetPathField<&Settings::disc>,
        .set_string = &SetPathField<&Settings::disc>,
    },
    {
        .id = "window.width",
        .type = SettingType::IntRange,
        .section = "window",
        .key = "width",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Saved window width in pixels",
        .default_int = 0,
        .int_min = 0,
        .int_max = 16384,
        .get_int = &GetUIntField<&Settings::window_width>,
        .set_int = &SetUIntField<&Settings::window_width>,
        .normalize_int = &NormalizePositive,
    },
    {
        .id = "window.height",
        .type = SettingType::IntRange,
        .section = "window",
        .key = "height",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Saved window height in pixels",
        .default_int = 0,
        .int_min = 0,
        .int_max = 16384,
        .get_int = &GetUIntField<&Settings::window_height>,
        .set_int = &SetUIntField<&Settings::window_height>,
        .normalize_int = &NormalizePositive,
    },
    {
        .id = "log.level",
        .type = SettingType::String,
        .section = "log",
        .key = "level",
        .cli_flag = "--log-level",
        .cli_usage = "--log-level LEVEL",
        .cli_group = "Settings",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Log error, warn, info or debug and above (default: info; [log] level in the file)",
        .default_string = "info",
        .get_string = &GetStrField<&Settings::log_level>,
        .set_string = &SetStrField<&Settings::log_level>,
    },
    {
        .id = "log.channels",
        .type = SettingType::String,
        .section = "log",
        .key = "channels",
        .cli_flag = "--log-channel",
        .cli_usage = "--log-channel SPEC",
        .cli_group = "Settings",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Per-channel log levels, e.g. cd=debug,spu=off ([log] channels in the file)",
        .get_string = &GetStrField<&Settings::log_channels>,
        .set_string = &SetStrField<&Settings::log_channels>,
    },
    {
        .id = "video.look_preset",
        .type = SettingType::Choice,
        .section = "video",
        .key = "look_preset",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Look Preset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .save_in_bulk = false,
        .help = "Curated visual preset (faithful, vanilla_plus, recommended, performance, "
                "steam_deck, hd_light, modern_hd, glow_hd, crisp, smooth, crt, or custom)",
        .menu_help = "Pick Performance for older PCs, Modern HD for widescreen, or HD Light for "
                     "lower GPU load.",
        .default_int = 0,
        .choices = kLookPresetChoices,
        .get_int = &GetLookPresetField,
        .set_int = &SetLookPresetField,
    },
    {
        .id = "video.internal_res",
        .type = SettingType::Choice,
        .section = "video",
        .key = "internal_res",
        .cli_flag = "--internal-res",
        .cli_usage = "--internal-res N",
        .cli_group = "Settings",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Rendering Resolution",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Draw at N times the PS1 resolution (default: 0 Auto matches the window)",
        .menu_help = "Higher resolution sharpens the image. Auto (Native) follows the monitor and "
                     "window size.",
        .default_int = 0,
        .choices = kInternalResChoices,
        .menu_choice_count = 9,
        .get_int = &GetUIntField<&Settings::internal_res>,
        .set_int = &SetUIntField<&Settings::internal_res>,
        .normalize_int = &NormalizeInternalRes,
    },
    {
        .id = "video.aspect",
        .type = SettingType::Choice,
        .section = "video",
        .key = "aspect",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Aspect Ratio",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Picture shape. Original matches the console on a TV, Native uses square pixels, "
                "Integer keeps sharp whole-pixel scaling, Stretch fills the window and 16:9 Crop "
                "trims the top and bottom.",
        .default_int = 0,
        .choices = kAspectChoices,
        .get_int = &GetIntField<&Settings::aspect_mode>,
        .set_int = &SetIntField<&Settings::aspect_mode>,
    },
    {
        .id = "video.widescreen",
        .type = SettingType::Choice,
        .section = "video",
        .key = "widescreen",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Widescreen",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Render more geometry or automatically match the current display",
        .default_int = 4,
        .choices = kWidescreenChoices,
        .get_int = &GetIntField<&Settings::widescreen_mode>,
        .set_int = &SetIntField<&Settings::widescreen_mode>,
    },
    {
        .id = "video.fullscreen",
        .type = SettingType::Bool,
        .section = "video",
        .key = "fullscreen",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Fullscreen",
        .apply_mode = ApplyMode::Immediate,
        .help = "Borderless fullscreen window",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fullscreen>,
        .set_bool = &SetBoolField<&Settings::fullscreen>,
    },
    {
        .id = "video.metrics_hud_mode",
        .type = SettingType::Choice,
        .section = "video",
        .key = "metrics_hud_mode",
        .cli_flag = "--hud-mode",
        .cli_usage = "--hud-mode N",
        .cli_group = "Developer",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Performance HUD",
        .apply_mode = ApplyMode::Immediate,
        .config_as_int = true,
        .help = "Performance HUD layout (0=Off, 1=Simple, 2=Detailed)",
        .default_int = 0,
        .choices = kMetricsHudChoices,
        .get_int = &GetIntField<&Settings::metrics_hud_mode>,
        .set_int = &SetIntField<&Settings::metrics_hud_mode>,
        .normalize_int = &NormalizeHudMode,
    },
    {
        .id = "video.filter",
        .type = SettingType::Choice,
        .section = "video",
        .key = "filter",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Output presentation filter (nearest or bilinear)",
        .default_int = 0,
        .choices = kFilterChoices,
        .get_int = &GetLinearFilterInt,
        .set_int = &SetLinearFilterInt,
    },
    {
        .id = "video.present_shader",
        .type = SettingType::Choice,
        .section = "video",
        .key = "present_shader",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Output Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, "
                "lanczos, cas, or fsr1)",
        .menu_help = "Choose how smooth or sharp the scaled image looks.",
        .default_int = 1,
        .choices = kOutputFilterChoices,
        .menu_choice_count = 2,
        .get_int = &GetIntField<&Settings::present_shader>,
        .set_int = &SetIntField<&Settings::present_shader>,
    },
    {
        .id = "video.tex_3d_filter",
        .type = SettingType::Choice,
        .section = "video",
        .key = "tex_3d_filter",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Texture sampling filter for 3D, sprites, and 2D (nearest, bilinear, "
                "sharp_bilinear, or pixel_art_aa)",
        .menu_help = "Blend texture pixels for a smoother look or keep them sharp.",
        .default_int = 0,
        .choices = kTexFilterChoices,
        .menu_choice_count = 2,
        .get_int = &GetIntField<&Settings::tex_3d_filter>,
        .set_int = &SetIntField<&Settings::tex_3d_filter>,
    },
    {
        .id = "video.texture_scale",
        .type = SettingType::Choice,
        .section = "video",
        .key = "texture_scale",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Upscale sprites and textures using the selected scaler (off, 2x, 4x, 8x, or 16x)",
        .menu_help = "Enlarge sprites and textures to smooth their edges.",
        .default_int = 0,
        .choices = kTexScaleChoices,
        .menu_choice_count = 2,
        .get_int = &GetIntField<&Settings::texture_scale>,
        .set_int = &SetIntField<&Settings::texture_scale>,
    },
    {
        .id = "video.texture_scale_algo",
        .type = SettingType::Choice,
        .section = "video",
        .key = "texture_scale_algo",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Scaler",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Pixel-art texture scaling algorithm (xbrz, mmpx, scalefx, hqx, omniscale, or "
                "adaptive)",
        .menu_help = "Change how texture scaling handles edges and details.",
        .default_int = 0,
        .choices = kTexScaleAlgoChoices,
        .menu_choice_count = 2,
        .get_int = &GetIntField<&Settings::texture_scale_algo>,
        .set_int = &SetIntField<&Settings::texture_scale_algo>,
    },
    {
        .id = "video.aa_mode",
        .type = SettingType::Choice,
        .section = "video",
        .key = "aa_mode",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Anti-Aliasing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Internal render target anti-aliasing (off, msaa_2x, msaa_4x, or ssaa_2x)",
        .menu_help = "Smooth jagged edges in the game scene.",
        .default_int = 0,
        .choices = kAaModeChoices,
        .menu_choice_count = 2,
        .get_int = &GetIntField<&Settings::aa_mode>,
        .set_int = &SetIntField<&Settings::aa_mode>,
    },
    {
        .id = "video.post_aa",
        .type = SettingType::Choice,
        .section = "video",
        .key = "post_aa",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Post AA",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Anti-aliasing pass before scaling (off, fxaa, or smaa); combines freely with the "
                "display effect",
        .menu_help = "Smooth edges in the finished image. Text may look softer.",
        .default_int = 0,
        .choices = kPostAaChoices,
        .menu_choice_count = 2,
        .get_int = &GetIntField<&Settings::post_aa_mode>,
        .set_int = &SetIntField<&Settings::post_aa_mode>,
    },
});

}

std::span<const SettingSpec> DisplaySettings() noexcept
{
    return kDisplaySettings;
}

}
