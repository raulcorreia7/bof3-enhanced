#include "engine/core/clock.h"
#include "engine/core/math/math.h"
#include "engine/platform/api/video_types.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"
#include "engine/settings/video_settings.h"

#include <array>
#include <cstdint>
#include <span>

namespace runtime::detail
{
namespace
{

int NormalizeInternalRes(std::int64_t raw)
{
    return static_cast<int>(
        core::math::Clamp<std::int64_t>(raw, 0, static_cast<std::int64_t>(kMaxInternalResSetting)));
}

int NormalizeHUDMode(std::int64_t raw)
{
    return static_cast<int>(
        core::math::Clamp<std::int64_t>(raw, kMetricsHUDOff, kMetricsHUDDetailed));
}

constexpr std::array<ChoiceOption, 9> kInternalResChoices = {{
    {"0", "Auto (Match Display)", 0},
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
    {"fit", "Fit", static_cast<int>(platform::gfx::AspectMode::Fit)},
    {"fit_crt", "Fit (CRT 4:3)", static_cast<int>(platform::gfx::AspectMode::FitCrt)},
    {"integer", "Integer", static_cast<int>(platform::gfx::AspectMode::Integer)},
    {"zoom_fill", "Fill (Zoom)", static_cast<int>(platform::gfx::AspectMode::ZoomFill)},
    {"stretch", "Stretch", static_cast<int>(platform::gfx::AspectMode::Stretch)},
}};

constexpr std::array<ChoiceOption, 6> kWidescreenChoices = {{
    {"off", "Off (4:3)", static_cast<int>(WidescreenMode::Off)},
    {"auto", "Auto (Match Display)", static_cast<int>(WidescreenMode::Auto)},
    {"16_10", "16:10", static_cast<int>(WidescreenMode::Aspect16x10)},
    {"16_9", "16:9", static_cast<int>(WidescreenMode::Aspect16x9)},
    {"21_9", "21:9", static_cast<int>(WidescreenMode::Aspect21x9)},
    {"32_9", "32:9", static_cast<int>(WidescreenMode::Aspect32x9)},
}};

constexpr std::array<ChoiceOption, 6> kLookPresetChoices = {{
    {"vanilla", "Vanilla", static_cast<int>(LookPreset::Vanilla)},
    {"enhanced", "Enhanced", static_cast<int>(LookPreset::Enhanced)},
    {"smooth", "Smooth", static_cast<int>(LookPreset::Smooth)},
    {"steam_deck", "Steam Deck", static_cast<int>(LookPreset::SteamDeck)},
    {"modern_hd", "Modern HD", static_cast<int>(LookPreset::ModernHd)},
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

constexpr std::array<ChoiceOption, 9> kOutputFilterChoices = {{
    {"sharp_bilinear", "Sharp Bilinear",
     static_cast<int>(platform::gfx::OutputFilter::SharpBilinear)},
    {"nearest", "Nearest", static_cast<int>(platform::gfx::OutputFilter::Nearest)},
    {"bilinear", "Bilinear", static_cast<int>(platform::gfx::OutputFilter::Bilinear)},
    {"bicubic", "Bicubic", static_cast<int>(platform::gfx::OutputFilter::Bicubic)},
    {"pixel_art_aa", "Pixel Art AA", static_cast<int>(platform::gfx::OutputFilter::PixelArtAA)},
    {"lanczos", "Lanczos", static_cast<int>(platform::gfx::OutputFilter::Lanczos)},
    {"cas", "Sharpen (CAS)", static_cast<int>(platform::gfx::OutputFilter::Cas)},
    {"fsr1", "AMD FSR 1", static_cast<int>(platform::gfx::OutputFilter::Fsr1)},
    {"pixel_art_smooth", "Pixel Art Smooth",
     static_cast<int>(platform::gfx::OutputFilter::PixelArtSmooth)},
}};

constexpr std::array<ChoiceOption, 5> kTexFilterChoices = {{
    {"nearest", "Nearest", static_cast<int>(platform::gfx::TextureFilter::Nearest)},
    {"bilinear", "Bilinear", static_cast<int>(platform::gfx::TextureFilter::Bilinear)},
    {"sharp_bilinear", "Sharp Bilinear",
     static_cast<int>(platform::gfx::TextureFilter::SharpBilinear)},
    {"pixel_art_aa", "Pixel Art AA", static_cast<int>(platform::gfx::TextureFilter::PixelArtAA)},
    {"pixel_art_smooth", "Pixel Art Smooth",
     static_cast<int>(platform::gfx::TextureFilter::PixelArtSmooth)},
}};

constexpr std::array<ChoiceOption, 4> kPixelArtSmoothingChoices = {{
    {"off", "Off", 0},
    {"subtle", "Subtle", 1},
    {"balanced", "Balanced", 2},
    {"strong", "Strong", 3},
}};

constexpr std::array<ChoiceOption, 5> kTexScaleChoices = {{
    {"off", "Off", static_cast<int>(platform::gfx::TextureScale::Off)},
    {"2x", "2x", static_cast<int>(platform::gfx::TextureScale::Scale2x)},
    {"4x", "4x", static_cast<int>(platform::gfx::TextureScale::Scale4x)},
    {"8x", "8x", static_cast<int>(platform::gfx::TextureScale::Scale8x)},
    {"16x", "16x", static_cast<int>(platform::gfx::TextureScale::Scale16x)},
}};

constexpr std::array<ChoiceOption, 4> kAaModeChoices = {{
    {"off", "Off", static_cast<int>(platform::gfx::AntiAliasMode::Off)},
    {"msaa_2x", "MSAA 2x", static_cast<int>(platform::gfx::AntiAliasMode::Msaa2x)},
    {"msaa_4x", "MSAA 4x", static_cast<int>(platform::gfx::AntiAliasMode::Msaa4x)},
    {"ssaa_2x", "SSAA 2x", static_cast<int>(platform::gfx::AntiAliasMode::Ssaa2x)},
}};

constexpr std::array<ChoiceOption, 3> kVsyncChoices = {{
    {"auto", "Auto", platform::gfx::kVsyncAuto},
    {"off", "Off", platform::gfx::kVsyncOff},
    {"on", "On", platform::gfx::kVsyncOn},
}};

constexpr std::array<ChoiceOption, 9> kFrameLimitChoices = {{
    {"vsync", "Follow VSync", kFrameLimitFollowVsync},
    {"adaptive", "Adaptive", kFrameLimitAdaptive},
    {"30", "30 FPS", core::clock::kFrameLimitFps30},
    {"60", "60 FPS", core::clock::kFrameLimitFps60},
    {"90", "90 FPS", core::clock::kFrameLimitFps90},
    {"120", "120 FPS", core::clock::kFrameLimitFps120},
    {"144", "144 FPS", core::clock::kFrameLimitFps144},
    {"240", "240 FPS", core::clock::kFrameLimitFps240},
    {"unlimited", "Unlimited", kFrameLimitUnlimited},
}};

constexpr std::array<ChoiceOption, 4> kPostAaChoices = {{
    {"off", "Off", static_cast<int>(platform::gfx::PostAaMode::None)},
    {"fxaa", "FXAA", static_cast<int>(platform::gfx::PostAaMode::Fxaa)},
    {"smaa", "SMAA", static_cast<int>(platform::gfx::PostAaMode::Smaa)},
    {"cmaa2", "CMAA2", static_cast<int>(platform::gfx::PostAaMode::Cmaa2)},
}};

constexpr std::array<ChoiceOption, 3> kMetricsHUDChoices = {{
    {"off", "Off", kMetricsHUDOff},
    {"simple", "Simple", kMetricsHUDSimple},
    {"detailed", "Detailed", kMetricsHUDDetailed},
}};

constexpr auto kBattleOcclusionChoices = std::to_array<ChoiceOption>({
    {"off", "Off", static_cast<int>(platform::gfx::BattleOcclusionMode::Off)},
    {"silhouette", "Silhouette", static_cast<int>(platform::gfx::BattleOcclusionMode::Silhouette)},
    {"translucent", "Translucent",
     static_cast<int>(platform::gfx::BattleOcclusionMode::Translucent)},
    {"contour", "Contour", static_cast<int>(platform::gfx::BattleOcclusionMode::Contour)},
    {"watercolor", "Watercolor", static_cast<int>(platform::gfx::BattleOcclusionMode::Watercolor)},
    {"soft_window", "Soft Window",
     static_cast<int>(platform::gfx::BattleOcclusionMode::SoftWindow)},
    {"fresnel_glass", "Fresnel Glass",
     static_cast<int>(platform::gfx::BattleOcclusionMode::FresnelGlass)},
    {"chrysm_echo", "Chrysm Echo",
     static_cast<int>(platform::gfx::BattleOcclusionMode::ChrysmEcho)},
    {"backlit_rim", "Backlit Rim",
     static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim)},
    {"dither_stipple", "Dithered Stipple",
     static_cast<int>(platform::gfx::BattleOcclusionMode::DitherStipple)},
    {"soft_cutaway", "Soft Cutaway",
     static_cast<int>(platform::gfx::BattleOcclusionMode::SoftCutaway)},
});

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
        .help = "Minimum message severity written to logs (default: info)",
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
        .help = "Custom log levels for specific game systems",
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
        .help = "Visual preset (vanilla, enhanced, smooth, steam_deck, modern_hd, or custom)",
        .menu_help = "Vanilla matches the original PS1 look. Modern HD gives sharp 4x visuals, "
                     "smooth edges, widescreen, modern shadows, and cleaner color at original "
                     "brightness.",
        .default_int = static_cast<int>(LookPreset::ModernHd),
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
        .menu_tier = SettingTier::Advanced,
        .label = "Render Resolution",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Internal 3D render scale (1x-8x or Auto). Auto matches display height cleanly "
                "(4x on 800p, 5x on 1080p, 6x on 1440p, 8x on 4K; capped at 2x on handheld APUs, "
                "low-power iGPUs, and <=4 GiB RAM hosts).",
        .menu_help = "Higher resolution makes 3D scenes and edges sharper. Auto (Match Display) "
                     "picks 4x on 800p, 5x on 1080p, 6x on 1440p, and 8x on 4K (capped at 2x on "
                     "handheld APUs, low-power iGPUs, and <=4 GiB RAM hosts).",
        .default_int = kDefaultInternalRes,
        .choices = kInternalResChoices,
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
        .menu_tier = SettingTier::Advanced,
        .label = "Screen Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "How the rendered frame fits the window. Fit uses square pixels, Fit (CRT 4:3) "
                "matches a console TV, Integer keeps sharp whole-pixel scaling, Fill (Zoom) fills "
                "the display without stretching, and Stretch fills the window.",
        .default_int = kDefaultAspectMode,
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
        .label = "Viewport (Widescreen)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Renders extra horizontal world geometry for a true wider field of view (not "
                "stretching). Auto matches the current display aspect.",
        .default_int = kDefaultWidescreenMode,
        .choices = kWidescreenChoices,
        .get_int = &GetIntField<&Settings::widescreen_mode>,
        .set_int = &SetIntField<&Settings::widescreen_mode>,
    },
    {
        .id = "video.vsync",
        .type = SettingType::Choice,
        .section = "video",
        .key = "vsync",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "VSync",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Vertical sync (auto, off, or on). Auto matches the display refresh; On forces "
                "driver vsync.",
        .default_int = platform::gfx::kVsyncAuto,
        .choices = kVsyncChoices,
        .get_int = &GetIntField<&Settings::vsync_mode>,
        .set_int = &SetIntField<&Settings::vsync_mode>,
    },
    {
        .id = "video.frame_limit",
        .type = SettingType::Choice,
        .section = "video",
        .key = "frame_limit",
        .cli_flag = "--frame-limit",
        .cli_usage = "--frame-limit MODE",
        .cli_group = "Settings",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Frame Limit",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Frame rate cap (vsync, adaptive, 30 to 240, or unlimited). Game speed stays the "
                "same.",
        .menu_help = "Limits how many frames per second are shown on screen without speeding up "
                     "or slowing down gameplay.",
        .default_int = core::clock::kFrameLimitFollowVsync,
        .choices = kFrameLimitChoices,
        .get_int = &GetIntField<&Settings::frame_limit>,
        .set_int = &SetIntField<&Settings::frame_limit>,
    },
    {
        .id = "video.decoupled_render",
        .type = SettingType::Bool,
        .section = "video",
        .key = "decoupled_render",
        .cli_flag = "--decoupled-render",
        .cli_usage = "--decoupled-render",
        .cli_group = "Settings",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Decoupled Render",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Draw frames at your frame limit or monitor refresh rate for smoother motion "
                "while keeping original game speed",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::decoupled_render>,
        .set_bool = &SetBoolField<&Settings::decoupled_render>,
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
        .default_bool = true,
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
        .menu_tier = SettingTier::Basic,
        .label = "Performance HUD",
        .apply_mode = ApplyMode::Immediate,
        .help = "Performance HUD layout (off, simple, or detailed)",
        .default_int = kMetricsHUDOff,
        .choices = kMetricsHUDChoices,
        .get_int = &GetIntField<&Settings::metrics_hud_mode>,
        .set_int = &SetIntField<&Settings::metrics_hud_mode>,
        .normalize_int = &NormalizeHUDMode,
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
        .help = "Controls how sharp or smooth the final image looks when scaled to your screen",
        .menu_help =
            "Controls how sharp or smooth the final image looks when scaled to your screen.",
        .default_int = static_cast<int>(platform::gfx::OutputFilter::PixelArtAA),
        .choices = kOutputFilterChoices,
        .get_int = &GetIntField<&Settings::present_shader>,
        .set_int = &SetIntField<&Settings::present_shader>,
    },
    {
        .id = "video.tex_3d_filter",
        .type = SettingType::Choice,
        .section = "video",
        .key = "tex_3d_filter",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Texture Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Texture filter for 3D surfaces, sprites, and 2D art (nearest, bilinear, "
                "sharp_bilinear, pixel_art_aa, or pixel_art_smooth)",
        .menu_help = "Smooths surface textures or keeps pixels sharp.",
        .default_int = static_cast<int>(platform::gfx::TextureFilter::PixelArtAA),
        .choices = kTexFilterChoices,
        .get_int = &GetIntField<&Settings::tex_3d_filter>,
        .set_int = &SetIntField<&Settings::tex_3d_filter>,
    },
    {
        .id = "video.pixel_art_smoothing",
        .type = SettingType::Choice,
        .section = "video",
        .key = "pixel_art_smoothing",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Pixel Art Smoothing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soften diagonal stair-step edges on sprites and pixel art "
                "(off, subtle, balanced, or strong).",
        .menu_help = "Rounds diagonal jagged edges on sprites while keeping fine pixel details.",
        .default_int = kDefaultPixelArtSmoothing,
        .choices = kPixelArtSmoothingChoices,
        .get_int = &GetIntField<&Settings::pixel_art_smoothing>,
        .set_int = &SetIntField<&Settings::pixel_art_smoothing>,
    },
    {
        .id = "video.sprite_contours",
        .type = SettingType::Bool,
        .section = "video",
        .key = "sprite_contours",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Smooth Sprite Outlines",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soften the steps along character outlines at 2x resolution or higher. "
                "Leaves faces, patterns and menus sharp.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::sprite_contours>,
        .set_bool = &SetBoolField<&Settings::sprite_contours>,
    },
    {
        .id = "video.texture_scale",
        .type = SettingType::Choice,
        .section = "video",
        .key = "texture_scale",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Texture Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Increase sprite and texture detail for smoother edges (off, 2x, 4x, 8x, or 16x)",
        .menu_help = "Enlarges sprites and textures cleanly to smooth blocky edges.",
        .default_int = static_cast<int>(platform::gfx::TextureScale::Scale4x),
        .choices = kTexScaleChoices,
        .get_int = &GetIntField<&Settings::texture_scale>,
        .set_int = &SetIntField<&Settings::texture_scale>,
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
        .help = "Smooth jagged 3D edges inside the scene (off, msaa_2x, msaa_4x, or ssaa_2x)",
        .menu_help = "Hardware MSAA or SSAA. Heavy on handhelds; prefer Edge Smoothing there.",
        .default_int = static_cast<int>(platform::gfx::AntiAliasMode::Off),
        .choices = kAaModeChoices,
        .get_int = &GetIntField<&Settings::aa_mode>,
        .set_int = &SetIntField<&Settings::aa_mode>,
    },
    {
        .id = "video.post_aa",
        .type = SettingType::Choice,
        .section = "video",
        .key = "post_aa",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Edge Smoothing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fast post-process edge smoothing across the finished image",
        .menu_help = "Fast edge smoothing across the finished image (recommended on handhelds).",
        .default_int = static_cast<int>(platform::gfx::PostAaMode::Cmaa2),
        .choices = kPostAaChoices,
        .get_int = &GetIntField<&Settings::post_aa_mode>,
        .set_int = &SetIntField<&Settings::post_aa_mode>,
    },
    {
        .id = "video.cas_sharpness",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "cas_sharpness",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "CAS Sharpness",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Sharpening strength when Output Filter is set to Sharpen (0 uses the default).",
        .default_int = 0,
        .int_min = 0,
        .int_max = 100,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::cas_sharpness>,
        .set_int = &SetIntField<&Settings::cas_sharpness>,
    },
    {
        .id = "display.battle_occlusion_reveal",
        .type = SettingType::Choice,
        .section = "display",
        .key = "battle_occlusion_reveal",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Battle Occlusion Reveal",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help =
            "Show fighters behind scenery (off, silhouette, translucent, contour, watercolor, "
            "soft_window, fresnel_glass, chrysm_echo, backlit_rim, dither_stipple, soft_cutaway).",
        .menu_help =
            "Backlit Rim outlines hidden fighters while keeping walls solid. "
            "Dithered Stipple shows scattered pixels. Soft Cutaway opens a feathered window.",
        .default_int = static_cast<int>(platform::gfx::BattleOcclusionMode::BacklitRim),
        .choices = kBattleOcclusionChoices,
        .get_int = &GetIntField<&Settings::battle_occlusion_reveal>,
        .set_int = &SetIntField<&Settings::battle_occlusion_reveal>,
    },
    {
        .id = "display.wide_boss_framing",
        .type = SettingType::Bool,
        .section = "display",
        .key = "wide_boss_framing",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Wide Boss Framing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Give large bosses more room on wide screens.",
        .menu_help = "Extend cropped wings and adjust framing without resizing the boss.",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::wide_boss_framing>,
        .set_bool = &SetBoolField<&Settings::wide_boss_framing>,
    },
});

}

std::span<const SettingSpec> DisplaySettings() noexcept
{
    return kDisplaySettings;
}

}
