#include "base/math.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace runtime::detail
{
namespace
{

int NormalizeHUDOpacity(std::int64_t raw)
{
    constexpr std::int64_t kMaxHUDOpacity = 100;
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kMaxHUDOpacity));
}

#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
constexpr std::array<ChoiceOption, 10> kSceneChoices = {{
    {"vanilla", "Vanilla", 0},
    {"crisp_hd", "Crisp HD", 1},
    {"hd2d", "2D HD", 2, "hd2d_warm"},
    {"hd2d_plus", "2D HD+", 3},
    {"cinematic_gi", "Cinematic GI", 4},
    {"christmas", "Christmas", 5},
    {"night", "Night", 6},
    {"dusk", "Golden Hour", 7},
    {"rainy", "Rainy Evening", 8},
    {"custom", "Custom", 9},
}};
#else
constexpr std::array<ChoiceOption, 5> kSceneChoices = {{
    {"vanilla", "Vanilla", 0},
    {"crisp_hd", "Crisp HD", 1},
    {"hd2d", "2D HD", 2, "hd2d_warm"},
    {"hd2d_plus", "2D HD+", 3},
    {"custom", "Custom", 4},
}};
#endif

constexpr std::array<ChoiceOption, 8> kClockChoices = {{
    {"off", "Off", 0},
    {"dawn", "Dawn", 1},
    {"day", "Noon", 2},
    {"dusk", "Dusk", 3},
    {"night", "Night", 4},
    {"fast", "5 min cycle", 5},
    {"slow", "20 min cycle", 6},
    {"golden", "Golden Hour", 7},
}};

constexpr std::array<ChoiceOption, 5> kWeatherChoices = {{
    {"off", "Off", 0},
    {"fireflies", "Fireflies", 1},
    {"rain", "Rain", 2},
    {"snow", "Snow", 3},
    {"leaves", "Petals & Leaves", 4},
}};

constexpr std::array<ChoiceOption, 5> kGradeChoices = {{
    {"off", "Original", 0},
    {"gold", "Warm Amber", 1},
    {"cool", "Cool", 2},
    {"rich", "Rich Color", 3},
    {"pastel", "Pastel", 4},
}};

constexpr std::array<ChoiceOption, 4> kUIFontChoices = {{
    {"game", "Game (Disc + BOF3 Pixel)", 0},
    {"pixel", "BOF3 Pixel", 1},
    {"modern", "Modern (Inter)", 2},
    {"game_hq", "Game HQ", 3},
}};

constexpr std::array<ChoiceOption, 5> kOpeningMovieChoices = {{
    {"auto", "Auto", 0},
    {"native", "Original Disc", 1},
    {"720", "720p (60fps)", 2},
    {"1080", "1080p (60fps)", 3},
    {"1440", "1440p (60fps)", 4},
}};

constexpr std::array<ChoiceOption, 3> kHdrChoices = {{
    {"off", "Off", 0},
    {"auto", "Auto", 1},
    {"on", "On", 2},
}};

constexpr std::array<ChoiceOption, 4> kTonemapChoices = {{
    {"none", "None", 0},
    {"reinhard", "Reinhard", 1},
    {"aces", "ACES", 2},
    {"agx", "AgX", 3},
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
    bool ambient_particles;
    bool ambient_occlusion;
    bool rim_lighting;
    bool light_shafts;
    bool environment_light;
    bool water_effects;
    bool footstep_particles;
    bool scene_detail;
};

#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
constexpr std::array<ScenePreset, 9> kScenePresets = {{
    // 0: Vanilla — 100% original parity, all scene lighting & FX off.
    {0, 65, 80, 80, 0, 0, 0, false, false, false, false, false, false, false, false, false},
    // 1: Crisp HD — clean low-overhead half-res GI + bilateral AO + surface detail (RPi3/Deck).
    {1, 55, 75, 70, 0, 0, 0, false, false, true, false, false, false, true, false, true},
    // 2: 2D HD — low lighting/shadows, ambient occlusion + environmental light, original palette.
    {1, 55, 75, 70, 0, 0, 0, false, false, true, false, false, true, false, false, true},
    // 3: 2D HD+ — high lighting/shadows, ambient occlusion + environmental light, original palette.
    {2, 65, 80, 80, 0, 0, 0, false, false, true, false, false, true, false, false, true},
    // 4: Cinematic GI — rich energy-conserving GI + 20-minute solar day/night cycle.
    {2, 80, 95, 85, 6, 0, 3, false, false, true, false, false, true, true, false, true},
    // 5: Christmas — crisp winter light + world-anchored snow + subtle mist.
    {2, 70, 85, 75, 2, 3, 2, true, false, true, false, false, true, true, false, true},
    // 6: Night — serene moonlit Oklab night + fireflies + soft mist.
    {2, 75, 90, 80, 4, 1, 0, true, false, true, false, false, true, true, false, true},
    // 7: Golden Hour — warm Kelvin sunset + drifting petals & leaves.
    {2, 75, 90, 85, 7, 4, 1, false, false, true, false, false, true, true, false, true},
    // 8: Rainy Evening — twilight rain streaks + cool tone + mist.
    {2, 70, 85, 80, 3, 2, 2, true, false, true, false, false, true, true, false, true},
}};
#else
constexpr std::array<ScenePreset, 4> kScenePresets = {{
    // 0: Vanilla — 100% original parity, all scene lighting & FX off.
    {0, 65, 80, 80, 0, 0, 0, false, false, false, false, false, false, false, false, false},
    // 1: Crisp HD — clean low-overhead half-res GI + bilateral AO + surface detail (RPi3/Deck).
    {1, 55, 75, 70, 0, 0, 0, false, false, true, false, false, false, true, false, true},
    // 2: 2D HD — low lighting/shadows, ambient occlusion + environmental light, original palette.
    {1, 55, 75, 70, 0, 0, 0, false, false, true, false, false, true, false, false, true},
    // 3: 2D HD+ — high lighting/shadows, ambient occlusion + environmental light, original palette.
    {2, 65, 80, 80, 0, 0, 0, false, false, true, false, false, true, false, false, true},
}};
#endif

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
    s.ambient_particles = p.ambient_particles;
    s.ambient_occlusion = p.ambient_occlusion;
    s.rim_lighting = p.rim_lighting;
    s.light_shafts = p.light_shafts;
    s.environment_light = p.environment_light;
    s.water_effects = p.water_effects;
    s.footstep_particles = p.footstep_particles;
    s.scene_detail = p.scene_detail;
}

bool MatchesScenePreset(const Settings& s, const ScenePreset& p, bool check_levels) noexcept
{
    const bool same_levels =
        !check_levels || (s.light_intensity == p.intensity && s.light_reach == p.reach &&
                          s.shadow_strength == p.strength);
    const bool same_fx =
        s.ambient_particles == p.ambient_particles && s.ambient_occlusion == p.ambient_occlusion &&
        s.rim_lighting == p.rim_lighting && s.light_shafts == p.light_shafts &&
        s.environment_light == p.environment_light && s.water_effects == p.water_effects &&
        s.footstep_particles == p.footstep_particles && s.scene_detail == p.scene_detail;
    return same_levels && same_fx && s.radiance_cascades == p.quality &&
           s.soft_shadows == p.quality && s.day_night_cycle == p.clock && s.weather == p.weather &&
           s.color_grade == p.grade && s.mist == p.mist;
}

int GetScenePreset(const Settings& s)
{
    constexpr auto kCustom = static_cast<int>(kScenePresets.size());
    for (std::size_t i = 0; i < kScenePresets.size(); ++i)
    {
        if (MatchesScenePreset(s, kScenePresets[i], i != 0U))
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

constexpr std::array<ChoiceOption, 4> kTexturePolicyChoices = {{
    {"all", "All Textures", 0},
    {"polys_only", "Polygons Only", 1},
    {"sprites_only", "Sprites Only", 2},
    {"smart", "Smart Hybrid", 3},
}};

constexpr std::array<ChoiceOption, 4> kMotionChoices = {{
    {"off", "Off", 0},
    {"standard", "Standard (60 fps)", 1},
    {"smooth", "Smooth (Display Hz)", 2},
    {"fluid", "Fluid (Display Hz)", 3},
}};

constexpr std::array<ChoiceOption, 4> kDitherChoices = {{
    {"auto", "Auto", 0},
    {"off", "Off", 1},
    {"on", "On", 2},
    {"deband", "Deband", 3},
}};

constexpr std::array<ChoiceOption, 4> kHUDCornerChoices = {{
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
#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
        .help = "Curated lighting and atmosphere preset (Vanilla, Crisp HD, 2D HD, 2D HD+, "
                "Cinematic GI, Christmas, Night, Golden Hour, Rainy Evening, or Custom). "
                "Vanilla switches every effect off.",
#else
        .help = "Curated lighting and atmosphere preset (Vanilla, Crisp HD, 2D HD, 2D HD+, or "
                "Custom). Vanilla switches every effect off.",
#endif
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
        .default_int = 65,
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
        .default_int = 80,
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
        .default_int = 80,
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
        .help = "Which textures filtering and scaling apply to (smart, all, polys_only, or "
                "sprites_only)",
        .menu_help = "Smart Hybrid keeps UI fonts and 2D sprites crisp while filtering 3D terrain.",
        .default_int = kDefaultTexturePolicy,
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
        .id = "video.hdr",
        .type = SettingType::Choice,
        .section = "video",
        .key = "hdr",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HDR Output",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Negotiate scRGB or HDR10 PQ swapchain output with automatic SDR fallback.",
        .default_int = 0,
        .choices = kHdrChoices,
        .get_int = &GetIntField<&Settings::hdr_mode>,
        .set_int = &SetIntField<&Settings::hdr_mode>,
    },
    {
        .id = "video.hdr_peak_nits",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "hdr_peak_nits",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HDR Peak Nits",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Target display peak luminance in nits (200 to 4000).",
        .default_int = 1000,
        .int_min = 200,
        .int_max = 4000,
        .int_step = 50,
        .get_int = &GetIntField<&Settings::hdr_peak_nits>,
        .set_int = &SetIntField<&Settings::hdr_peak_nits>,
    },
    {
        .id = "video.hdr_paper_white_nits",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "hdr_paper_white_nits",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HDR Paper White Nits",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Reference white luminance for isolated GameUI and SDR surfaces (80 to 500).",
        .default_int = 200,
        .int_min = 80,
        .int_max = 500,
        .int_step = 10,
        .get_int = &GetIntField<&Settings::hdr_paper_white_nits>,
        .set_int = &SetIntField<&Settings::hdr_paper_white_nits>,
    },
    {
        .id = "video.tonemap",
        .type = SettingType::Choice,
        .section = "video",
        .key = "tonemap",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Tone Mapping",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Tone mapping curve applied before swapchain encoding (none, reinhard, aces, agx).",
        .default_int = 0,
        .choices = kTonemapChoices,
        .get_int = &GetIntField<&Settings::tonemap_mode>,
        .set_int = &SetIntField<&Settings::tonemap_mode>,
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
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::precise_geometry>,
        .set_bool = &SetBoolField<&Settings::precise_geometry>,
    },
    {
        .id = "video.motion_interpolation",
        .type = SettingType::Choice,
        .section = "video",
        .key = "motion_interpolation",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Motion Smoothing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Smooth compatible field geometry between 30 Hz frames (off, standard, smooth, "
                "or fluid). Uses original poses at cuts and keeps game timing.",
        .default_int = 0,
        .choices = kMotionChoices,
        .get_int = &GetIntField<&Settings::motion_interpolation>,
        .set_int = &SetIntField<&Settings::motion_interpolation>,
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
        .id = "video.hud_opacity",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "hud_opacity",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HUD Opacity",
        .apply_mode = ApplyMode::Immediate,
        .help = "HUD background opacity percent",
        .default_int = kDefaultHUDOpacity,
        .int_min = 0,
        .int_max = 100,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::hud_opacity>,
        .set_int = &SetIntField<&Settings::hud_opacity>,
        .normalize_int = &NormalizeHUDOpacity,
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
        .choices = kHUDCornerChoices,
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
    {
        .id = "video.ui_font",
        .type = SettingType::Choice,
        .section = "video",
        .key = "ui_font",
        .config_section = "display.hud",
        .config_key = "ui_font",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "UI Font",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Font used for Enhanced menus and localized text (game matches the disc skin with "
                "BOF3 pixel fallback, pixel uses the built-in BOF3 bitmap font everywhere, modern "
                "uses Inter or a custom TTF override, game_hq uses 2x smoothed BOF3 glyphs)",
        .default_int = 0,
        .choices = kUIFontChoices,
        .get_int = &GetIntField<&Settings::ui_font>,
        .set_int = &SetIntField<&Settings::ui_font>,
    },
    {
        .id = "display.opening_movie",
        .type = SettingType::Choice,
        .section = "display",
        .key = "opening_movie",
        .config_section = "display.resolution",
        .config_key = "opening_movie",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Opening Movie (60fps Pack)",
        .apply_mode = ApplyMode::Restart,
        .help = "Choose the opening movie tier when an optional 60fps pack is installed via "
                "Browse Mods; falls back to the disc movie otherwise",
        .default_int = 0,
        .choices = kOpeningMovieChoices,
        .get_int = &GetIntField<&Settings::opening_movie_tier>,
        .set_int = &SetIntField<&Settings::opening_movie_tier>,
    },
});

}

std::span<const SettingSpec> SceneSettings() noexcept
{
    return kSceneSettings;
}

}
