#include "base/math.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace engine::settings_detail
{
namespace
{

int NormalizeHudOpacity(std::int64_t raw)
{
    constexpr std::int64_t kMaxHudOpacity = 100;
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kMaxHudOpacity));
}

constexpr std::array<ChoiceOption, 9> kSceneChoices = {{
    {"original", "Original", 0},
    {"subtle", "Subtle", 1},
    {"remastered", "Remastered", 2},
    {"vivid", "Vivid", 3},
    {"dusk", "Golden Hour", 4},
    {"moonlit", "Moonlit", 5},
    {"rainy", "Rainy Evening", 6},
    {"seasons", "Winter", 7},
    {"custom", "Custom", 8},
}};

constexpr std::array<ChoiceOption, 7> kClockChoices = {{
    {"off", "Off", 0},
    {"dawn", "Dawn", 1},
    {"day", "Noon", 2},
    {"dusk", "Dusk", 3},
    {"night", "Night", 4},
    {"fast", "5 min cycle", 5},
    {"slow", "20 min cycle", 6},
}};

constexpr std::array<ChoiceOption, 5> kWeatherChoices = {{
    {"off", "Off", 0},
    {"fireflies", "Fireflies", 1},
    {"rain", "Rain", 2},
    {"snow", "Snow", 3},
    {"leaves", "Leaves", 4},
}};

constexpr std::array<ChoiceOption, 5> kGradeChoices = {{
    {"off", "Original", 0},
    {"gold", "Amber", 1},
    {"cool", "Cool", 2},
    {"rich", "Rich Color", 3},
    {"pastel", "Pastel", 4},
}};

struct ScenePreset
{
    int quality;
    int intensity;
    int reach;
    int strength;
    int clock;
    int weather;
    int grade;
    bool mist;
};

constexpr std::array<ScenePreset, 8> kScenePresets = {{
    {0, 100, 100, 100, 0, 0, 0, false},
    {1, 100, 100, 80, 0, 0, 0, false},
    {2, 100, 100, 100, 0, 0, 0, false},
    {2, 150, 135, 120, 0, 0, 3, false},
    {2, 110, 125, 115, 3, 4, 1, false},
    {2, 120, 110, 90, 4, 1, 0, true},
    {2, 115, 115, 90, 3, 2, 2, true},
    {2, 100, 110, 85, 2, 3, 2, true},
}};

void SetScenePreset(Settings& s, int value)
{
    if (value < 0 || !std::cmp_less(value, kScenePresets.size()))
    {
        return;
    }
    const auto& p = kScenePresets[static_cast<std::size_t>(value)];
    s.radiance_cascades = p.quality;
    s.soft_shadows = p.quality;
    if (p.quality != 0)
    {
        s.light_intensity = p.intensity;
        s.light_reach = p.reach;
        s.shadow_strength = p.strength;
    }
    s.day_night_cycle = p.clock;
    s.weather = p.weather;
    s.color_grade = p.grade;
    s.mist = p.mist;
    s.ambient_particles = p.quality != 0;
    s.ambient_occlusion = p.quality == 2;
    s.rim_lighting = p.quality == 2;
    s.light_shafts = p.quality == 2;
    s.environment_light = p.quality == 2;
    s.water_effects = p.quality == 2;
    s.footstep_particles = p.quality == 2;
    s.scene_detail = p.quality == 2;
}

int GetScenePreset(const Settings& s)
{
    constexpr auto kCustom = static_cast<int>(kScenePresets.size());
    const bool full = s.radiance_cascades == 2;
    const std::array toggles{s.ambient_occlusion, s.rim_lighting,  s.light_shafts,
                             s.environment_light, s.water_effects, s.footstep_particles,
                             s.scene_detail};
    if (s.soft_shadows != s.radiance_cascades ||
        s.ambient_particles != (s.radiance_cascades != 0) ||
        !std::ranges::all_of(toggles, [full](bool enabled) { return full == enabled; }))
    {
        return kCustom;
    }
    for (std::size_t i = 0; i < kScenePresets.size(); ++i)
    {
        const auto& p = kScenePresets[i];
        const bool same_levels =
            i == 0 || (s.light_intensity == p.intensity && s.light_reach == p.reach &&
                       s.shadow_strength == p.strength);
        if (same_levels && s.radiance_cascades == p.quality && s.day_night_cycle == p.clock &&
            s.weather == p.weather && s.color_grade == p.grade && s.mist == p.mist)
        {
            return static_cast<int>(i);
        }
    }
    return kCustom;
}

constexpr std::array<ChoiceOption, 3> kRadianceChoices = {{
    {"off", "Off", 0},
    {"low", "Low", 1},
    {"high", "High", 2},
}};

constexpr std::array<ChoiceOption, 9> kDisplayEffectChoices = {{
    {"off", "Off", 0},
    {"crt", "CRT Light", 1},
    {"selective_glow", "Selective Glow", 7},
    {"crt_heavy", "CRT Heavy", 2},
    {"ntsc", "NTSC Composite", 3},
    {"lcd", "LCD Grid", 4},
    {"ntsc_crt", "NTSC + CRT Light", 5},
    {"ntsc_crt_heavy", "NTSC + CRT Heavy", 6},
    {"cool_shadows", "Cool Shadows", 8},
}};

constexpr std::array<ChoiceOption, 3> kTexturePolicyChoices = {{
    {"all", "All Textures", 0},
    {"polys_only", "Polygons Only", 1},
    {"sprites_only", "Sprites Only", 2},
}};

constexpr std::array<ChoiceOption, 4> kDitherChoices = {{
    {"auto", "Auto", 0},
    {"off", "Off", 1},
    {"on", "On", 2},
    {"deband", "Deband", 3},
}};

constexpr std::array<ChoiceOption, 3> kVsyncChoices = {{
    {"auto", "Auto", 0},
    {"off", "Off", 1},
    {"on", "On", 2},
}};

constexpr std::array<ChoiceOption, 4> kHudCornerChoices = {{
    {"top_left", "Top Left", 0},
    {"top_right", "Top Right", 1},
    {"bottom_left", "Bottom Left", 2},
    {"bottom_right", "Bottom Right", 3},
}};

constexpr auto kSceneSettings = std::to_array<SettingSpec>({
    {
        .id = "video.scene_preset",
        .type = SettingType::Choice,
        .section = "video",
        .key = "scene_preset",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Scene Preset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .save_in_bulk = false,
        .help = "Try Remastered for reactive light or choose a mood. Original switches every "
                "effect off.",
        .default_int = 0,
        .choices = kSceneChoices,
        .get_int = &GetScenePreset,
        .set_int = &SetScenePreset,
    },
    {
        .id = "video.day_night_cycle",
        .type = SettingType::Choice,
        .section = "video",
        .key = "day_night_cycle",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Day / Night Cycle",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Outdoor lighting follows game time or stays at your chosen hour.",
        .default_int = 0,
        .choices = kClockChoices,
        .get_int = &GetIntField<&Settings::day_night_cycle>,
        .set_int = &SetIntField<&Settings::day_night_cycle>,
    },
    {
        .id = "video.weather",
        .type = SettingType::Choice,
        .section = "video",
        .key = "weather",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Weather",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Choose an outdoor effect for woods, roads and fishing areas.",
        .default_int = 0,
        .choices = kWeatherChoices,
        .get_int = &GetIntField<&Settings::weather>,
        .set_int = &SetIntField<&Settings::weather>,
    },
    {
        .id = "video.color_grade",
        .type = SettingType::Choice,
        .section = "video",
        .key = "color_grade",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Color Grade",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Change the world palette while preserving the original interface.",
        .default_int = 0,
        .choices = kGradeChoices,
        .get_int = &GetIntField<&Settings::color_grade>,
        .set_int = &SetIntField<&Settings::color_grade>,
    },
    {
        .id = "video.mist",
        .type = SettingType::Bool,
        .section = "video",
        .key = "mist",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Drifting Mist",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add thin bands of moving mist outdoors.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mist>,
        .set_bool = &SetBoolField<&Settings::mist>,
    },
    {
        .id = "video.scene_detail",
        .type = SettingType::Bool,
        .section = "video",
        .key = "scene_detail",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Surface Detail",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Bring out fine texture on terrain and architecture.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::scene_detail>,
        .set_bool = &SetBoolField<&Settings::scene_detail>,
    },
    {
        .id = "video.radiance_cascades",
        .type = SettingType::Choice,
        .section = "video",
        .key = "radiance_cascades",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Radiance Cascades",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Local lighting from field and battle effects on Vulkan (off, low, high)",
        .menu_help = "Low adds a subtle glow. High casts stronger, longer-range colored light.",
        .default_int = 0,
        .choices = kRadianceChoices,
        .get_int = &GetIntField<&Settings::radiance_cascades>,
        .set_int = &SetIntField<&Settings::radiance_cascades>,
    },
    {
        .id = "video.soft_shadows",
        .type = SettingType::Choice,
        .section = "video",
        .key = "soft_shadows",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Soft Shadows",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soft shadows from actors, walls and models on Vulkan (off, low, high)",
        .menu_help = "Cast shadows from actors and scenery. High extends the soft edges.",
        .default_int = 0,
        .choices = kRadianceChoices,
        .get_int = &GetIntField<&Settings::soft_shadows>,
        .set_int = &SetIntField<&Settings::soft_shadows>,
    },
    {
        .id = "video.light_intensity",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "light_intensity",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Light Intensity",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Brightness of colored light and shafts",
        .default_int = 100,
        .int_min = 25,
        .int_max = 200,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::light_intensity>,
        .set_int = &SetIntField<&Settings::light_intensity>,
    },
    {
        .id = "video.light_reach",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "light_reach",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Light Reach",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Distance traveled by light from fires and spells",
        .default_int = 100,
        .int_min = 25,
        .int_max = 150,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::light_reach>,
        .set_int = &SetIntField<&Settings::light_reach>,
    },
    {
        .id = "video.shadow_strength",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "shadow_strength",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Shadow Strength",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Darkness of projected sprite shadows",
        .default_int = 100,
        .int_min = 25,
        .int_max = 175,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::shadow_strength>,
        .set_int = &SetIntField<&Settings::shadow_strength>,
    },
    {
        .id = "video.ambient_occlusion",
        .type = SettingType::Bool,
        .section = "video",
        .key = "ambient_occlusion",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Ambient Occlusion",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shade creases and ground near sprites using screen-space coverage",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::ambient_occlusion>,
        .set_bool = &SetBoolField<&Settings::ambient_occlusion>,
    },
    {
        .id = "video.rim_lighting",
        .type = SettingType::Bool,
        .section = "video",
        .key = "rim_lighting",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Rim Lighting",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Catch light on exposed edges of nearby sprites",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::rim_lighting>,
        .set_bool = &SetBoolField<&Settings::rim_lighting>,
    },
    {
        .id = "video.light_shafts",
        .type = SettingType::Bool,
        .section = "video",
        .key = "light_shafts",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Light Shafts",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Draw short rays through gaps around bright light sources",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::light_shafts>,
        .set_bool = &SetBoolField<&Settings::light_shafts>,
    },
    {
        .id = "video.ambient_particles",
        .type = SettingType::Bool,
        .section = "video",
        .key = "ambient_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Ambient Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add drifting dust, leaves and sparks in selected areas",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::ambient_particles>,
        .set_bool = &SetBoolField<&Settings::ambient_particles>,
    },
    {
        .id = "video.environment_light",
        .type = SettingType::Bool,
        .section = "video",
        .key = "environment_light",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Environmental Light",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Animate cloud shadows and dappled light outdoors",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::environment_light>,
        .set_bool = &SetBoolField<&Settings::environment_light>,
    },
    {
        .id = "video.water_effects",
        .type = SettingType::Bool,
        .section = "video",
        .key = "water_effects",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Water Effects",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add ripples, reflections and caustics in fishing areas",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::water_effects>,
        .set_bool = &SetBoolField<&Settings::water_effects>,
    },
    {
        .id = "video.footstep_particles",
        .type = SettingType::Bool,
        .section = "video",
        .key = "footstep_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Footstep Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Kick up leaves or dust while walking in selected areas",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::footstep_particles>,
        .set_bool = &SetBoolField<&Settings::footstep_particles>,
    },
    {
        .id = "video.display_effect",
        .type = SettingType::Choice,
        .section = "video",
        .key = "display_effect",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Display Effect",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Display-side effect after scaling (off, crt, crt_heavy, ntsc, lcd, "
                "ntsc_crt, ntsc_crt_heavy, selective_glow, or cool_shadows)",
        .menu_help = "Apply a screen effect, such as CRT, to the final image.",
        .default_int = 0,
        .choices = kDisplayEffectChoices,
        .menu_choice_count = 3,
        .get_int = &GetIntField<&Settings::display_effect>,
        .set_int = &SetIntField<&Settings::display_effect>,
    },
    {
        .id = "video.texture_policy",
        .type = SettingType::Choice,
        .section = "video",
        .key = "texture_policy",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Policy",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help =
            "Which textures the 3D texture filter applies to (all, polys_only, or sprites_only)",
        .menu_help = "Choose whether filtering affects models, sprites, or both.",
        .default_int = 0,
        .choices = kTexturePolicyChoices,
        .get_int = &GetIntField<&Settings::texture_policy>,
        .set_int = &SetIntField<&Settings::texture_policy>,
    },
    {
        .id = "video.dither",
        .type = SettingType::Choice,
        .section = "video",
        .key = "dither",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Dithering",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "PS1 15-bit dithering mode (auto, off, on, or deband)",
        .default_int = 0,
        .choices = kDitherChoices,
        .get_int = &GetIntField<&Settings::dither_mode>,
        .set_int = &SetIntField<&Settings::dither_mode>,
    },
    {
        .id = "video.color_24bit",
        .type = SettingType::Bool,
        .section = "video",
        .key = "color_24bit",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "24-bit Color",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "24-bit color output instead of 15-bit PS1 RGB555",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::color_24bit>,
        .set_bool = &SetBoolField<&Settings::color_24bit>,
    },
    {
        .id = "video.chroma_smooth",
        .type = SettingType::Bool,
        .section = "video",
        .key = "chroma_smooth",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "FMV Chroma Smoothing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Smooth 24-bit MDEC movie chroma blocks while preserving luminance detail",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::chroma_smooth>,
        .set_bool = &SetBoolField<&Settings::chroma_smooth>,
    },
    {
        .id = "video.precise_geometry",
        .type = SettingType::Bool,
        .section = "video",
        .key = "precise_geometry",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Precise Geometry",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep fractional vertex positions and perspective-correct textures above 1x.",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::precise_geometry>,
        .set_bool = &SetBoolField<&Settings::precise_geometry>,
    },
    {
        .id = "video.motion_interpolation",
        .type = SettingType::Bool,
        .section = "video",
        .key = "motion_interpolation",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Experimental Motion Smoothing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Smooth compatible field geometry between frames. Use original poses at cuts and "
                "keep game timing.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::motion_interpolation>,
        .set_bool = &SetBoolField<&Settings::motion_interpolation>,
    },
    {
        .id = "video.flash_reduction",
        .type = SettingType::Bool,
        .section = "video",
        .key = "flash_reduction",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Flash Reduction",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soften full-screen white flashes",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::flash_reduction>,
        .set_bool = &SetBoolField<&Settings::flash_reduction>,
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
        .help = "Vertical sync mode",
        .default_int = 1,
        .choices = kVsyncChoices,
        .get_int = &GetIntField<&Settings::vsync_mode>,
        .set_int = &SetIntField<&Settings::vsync_mode>,
    },
    {
        .id = "video.hud_opacity",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "hud_opacity",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HUD Opacity",
        .apply_mode = ApplyMode::Immediate,
        .help = "HUD background opacity percent",
        .default_int = kDefaultHudOpacity,
        .int_min = 0,
        .int_max = 100,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::hud_opacity>,
        .set_int = &SetIntField<&Settings::hud_opacity>,
        .normalize_int = &NormalizeHudOpacity,
    },
    {
        .id = "video.hud_corner",
        .type = SettingType::Choice,
        .section = "video",
        .key = "hud_corner",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HUD Position",
        .apply_mode = ApplyMode::Immediate,
        .help = "Corner for the performance HUD",
        .default_int = 0,
        .choices = kHudCornerChoices,
        .get_int = &GetIntField<&Settings::hud_corner>,
        .set_int = &SetIntField<&Settings::hud_corner>,
    },
    {
        .id = "gameplay.input_display",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "input_display",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Input Display",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "On-screen controller input overlay",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::input_display>,
        .set_bool = &SetBoolField<&Settings::input_display>,
    },
    {
        .id = "gameplay.info_panel",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "info_panel",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Info Panel",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Enemy HP, steal and drop in battle; encounter steps and desert water on the field",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::info_panel>,
        .set_bool = &SetBoolField<&Settings::info_panel>,
    },
    {
        .id = "gameplay.master_alert",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "master_alert",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Master Lesson Alert",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Show a notice when a party member can learn a skill from their master",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::master_alert>,
        .set_bool = &SetBoolField<&Settings::master_alert>,
    },
    {
        .id = "video.show_fps",
        .type = SettingType::Bool,
        .section = "video",
        .key = "show_fps",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Legacy flag selecting the simple HUD when metrics_hud_mode is 0",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::show_fps>,
        .set_bool = &SetBoolField<&Settings::show_fps>,
    },
    {
        .id = "video.debug_vram",
        .type = SettingType::Bool,
        .section = "video",
        .key = "debug_vram",
        .menu_page = SettingPage::Developer,
        .menu_tier = SettingTier::Basic,
        .label = "VRAM Viewer",
        .apply_mode = ApplyMode::Immediate,
        .help = "Show the full 1024x512 PS1 VRAM",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::debug_vram>,
        .set_bool = &SetBoolField<&Settings::debug_vram>,
    },
});

}

std::span<const SettingSpec> SceneSettings() noexcept
{
    return kSceneSettings;
}

}
