#include "engine/core/math/math.h"
#include "engine/platform/api/video_types.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace runtime::detail
{
namespace
{

int NormalizeHUDOpacity(std::int64_t raw)
{
    constexpr std::int64_t kMaxHUDOpacity = 100;
    return static_cast<int>(core::math::Clamp<std::int64_t>(raw, 0, kMaxHUDOpacity));
}

int NormalizeUIScalePercent(std::int64_t raw)
{
    return static_cast<int>(
        core::math::Clamp<std::int64_t>(raw, kMinUIScalePercent, kMaxUIScalePercent));
}

int NormalizeUIAxisScalePercent(std::int64_t raw)
{
    return static_cast<int>(core::math::Clamp<std::int64_t>(raw, kHardMinUIAxisScalePercent,
                                                            kHardMaxUIAxisScalePercent));
}

void SetLegacyUIScalePercent(Settings& s, int value)
{
    const int clamped = NormalizeUIScalePercent(value);
    s.ui_scale_percent = clamped;
    s.ui_scale_x_percent = NormalizeUIAxisScalePercent(clamped);
    s.ui_scale_y_percent = NormalizeUIAxisScalePercent(clamped);
    s.ui_font_scale_percent = clamped;
}

constexpr std::array<ChoiceOption, 6> kSceneChoices = {{
    {"vanilla", "Vanilla", 0},
    {"crisp_hd", "Crisp HD", 1},
    {"hd2d", "2D HD", 2},
    {"hd2d_plus", "2D HD+", 3},
    {"diorama", "Diorama", 5},
    {"custom", "Custom", 4},
}};

constexpr std::array<ChoiceOption, 4> kExpPbrChoices = {{
    {"off", "Standard", 0},
    {"anisotropic_cel", "Stylized Metals & Cloth", 1},
    {"chrysm_iridescence", "Iridescent Crystal Sheen", 2},
    {"hybrid_plus", "Metal, Cloth and Crystal", 3},
}};

constexpr std::array<ChoiceOption, 4> kExpShadowChoices = {{
    {"off", "Standard", 0},
    {"raymarch_umbra", "Deep Shadows", 1},
    {"emitter_volumetrics", "Light Beams", 2},
    {"hybrid_plus", "Deep Shadows and Beams", 3},
}};

constexpr std::array<ChoiceOption, 4> kExpSpellAuraChoices = {{
    {"off", "Standard", 0},
    {"elemental_prism", "Spell Glow and Heat Haze", 1},
    {"halo_ribbons", "Character Halos", 2},
    {"hybrid_plus", "Spell Glow and Halos", 3},
}};

constexpr std::array<ChoiceOption, 11> kClockChoices = {{
    {"off", "Off", 0},
    {"fast", "5 min cycle", 5},
    {"slow", "20 min cycle", 6},
    {"dawn", "Dawn", 1},
    {"day", "Noon", 2},
    {"golden", "Golden Hour", 7},
    {"dusk", "Dusk", 3},
    {"blue_hour", "Blue Hour", 8},
    {"night", "Night", 4},
    {"overcast", "Overcast", 9},
    {"blood_moon", "Blood Moon", 10},
}};

constexpr std::array<ChoiceOption, 12> kWeatherChoices = {{
    {"off", "Off", 0},
    {"showers", "Changing Skies", 11},
    {"drizzle", "Drizzle", 9},
    {"rain", "Rain", 2},
    {"storm", "Storm", 5},
    {"snow", "Snow", 3},
    {"blizzard", "Blizzard", 10},
    {"sandstorm", "Sandstorm", 7},
    {"leaves", "Petals & Leaves", 4},
    {"fireflies", "Fireflies", 1},
    {"embers", "Embers / Ash", 6},
    {"chrysm_motes", "Chrysm Motes", 8},
}};

constexpr std::array<ChoiceOption, 9> kGradeChoices = {{
    {"off", "Original", 0},
    {"filmic_neutral", "Filmic Neutral", 5},
    {"vibrant_jrpg", "Vibrant JRPG", 6},
    {"rich", "Rich Color", 3},
    {"gold", "Warm Amber", 1},
    {"cool", "Cool", 2},
    {"pastel", "Pastel", 4},
    {"twilight_noir", "Twilight Noir", 7},
    {"sepia_memory", "Sepia Memory", 8},
}};

constexpr std::array<ChoiceOption, 4> kUIFontChoices = {{
    {"game", "Classic", kClassicUIFont},
    {"pixel", "BOF3 Pixel", 1},
    {"modern", "Modern", kModernUIFont},
    {"game_hq", "Game HQ", 3},
}};

constexpr std::array<ChoiceOption, 4> kUILayoutStyleChoices = {{
    {"modern", "Modern", kUILayoutModern},
    {"compact", "Compact", kUILayoutCompact},
    {"handheld", "Handheld", kUILayoutHandheld},
    {"classic", "Classic", kUILayoutClassic},
}};

constexpr std::array<ChoiceOption, 4> kUIThemeStyleChoices = {{
    {"midnight_slate", "Midnight Slate", kUIThemeMidnightSlate},
    {"chrysm_azure", "Chrysm Azure", kUIThemeChrysmAzure},
    {"warm_paper", "Warm Paper", kUIThemeWarmPaper},
    {"high_contrast", "High Contrast", kUIThemeHighContrast},
}};

constexpr std::array<ChoiceOption, 3> kUIMotionFeelChoices = {{
    {"instant", "Instant", kUIMotionInstant},
    {"crisp", "Crisp", kUIMotionCrisp},
    {"fluid", "Fluid", kUIMotionFluid},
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

constexpr std::array<ChoiceOption, 5> kTonemapChoices = {{
    {"none", "None", 0},
    {"reinhard", "Reinhard", 1},
    {"aces", "ACES", 2},
    {"agx", "AgX", 3},
    {"khronos_pbr_neutral", "Khronos PBR Neutral", 4},
}};

constexpr int kMinLightPercent = 25;
constexpr int kMaxLightIntensity = 300;
constexpr int kMaxLightReach = 250;
constexpr int kMaxShadowStrength = 250;

struct SceneLightLevels
{
    int intensity;
    int reach;
    int strength;
};

constexpr SceneLightLevels kSubtleLights{75, 90, 75};
constexpr SceneLightLevels kBalancedLights{100, 115, 100};
constexpr SceneLightLevels kStrongLights{125, 135, 125};
constexpr SceneLightLevels kDioramaLights{130, 140, 135};

struct ScenePreset
{
    int quality = 0;
    SceneLightLevels lights{kDefaultLightIntensity, kDefaultLightReach, kDefaultShadowStrength};
    int clock = 0;
    int weather = 0;
    int grade = 0;
    int ambient_particles = 0;
    int ambient_occlusion = 0;
    int rim_lighting = 0;
    int water_effects = 0;
    int scene_detail = 0;
    int depth_fog = 0;
    int surface_sheen = 0;
    int depth_of_field = 0;
    int bloom = 0;
    bool radiance_all_lighting = false;
    bool modern_shadows = false;
    bool modern_lighting = false;
    bool diorama_details = false;
    int contact_shadows = 0;
    int pbr_micro_relief = 0;
    int spell_impact_fx = 0;
    int spell_particles = 0;
    int pbr_shading = 0;
    int combat_particles = 0;
    int status_aura_fx = 0;
    int battle_modern_fx = 0;
    int experimental_pbr_mode = 0;
    int experimental_shadow_mode = 0;
    int experimental_spell_aura_mode = 0;
};

// The final choice denotes individual settings. Its ID stays stable as presets are added.
constexpr std::array<ScenePreset, kSceneChoices.size() - 1U> kScenePresets = {{
    // 0: Vanilla, all scene lighting and FX off.
    {},
    // 1: Crisp HD, restrained in-world light sources with grounded contact shadows and AO.
    {.quality = 1,
     .lights = kSubtleLights,
     .grade = 0,
     .ambient_occlusion = 1,
     .modern_shadows = true,
     .modern_lighting = true,
     .contact_shadows = 1},
    // 2: 2D HD, balanced HD-2D remaster look with radiance, PBR, bloom, water, and spell FX.
    {.quality = 2,
     .lights = kBalancedLights,
     .grade = 0,
     .ambient_occlusion = 2,
     .rim_lighting = 1,
     .water_effects = 1,
     .scene_detail = 2,
     .bloom = 1,
     .modern_shadows = true,
     .modern_lighting = true,
     .contact_shadows = 1,
     .spell_impact_fx = 1,
     .spell_particles = 1,
     .pbr_shading = 1,
     .combat_particles = 1,
     .battle_modern_fx = 1},
    // 3: 2D HD+, full showcase remaster with all-lighting radiance, PBR, and elemental spell
    //    auras without forcing scenery dimming or dark grades.
    {.quality = 3,
     .lights = kStrongLights,
     .grade = 0,
     .ambient_occlusion = 3,
     .rim_lighting = 3,
     .water_effects = 3,
     .scene_detail = 2,
     .depth_fog = 1,
     .surface_sheen = 2,
     .bloom = 3,
     .radiance_all_lighting = true,
     .modern_shadows = true,
     .modern_lighting = true,
     .contact_shadows = 2,
     .pbr_micro_relief = 2,
     .spell_impact_fx = 2,
     .spell_particles = 2,
     .pbr_shading = 3,
     .combat_particles = 2,
     .status_aura_fx = 2,
     .battle_modern_fx = 2,
     .experimental_pbr_mode = 3,
     .experimental_shadow_mode = 0,
     .experimental_spell_aura_mode = 3},
    // 5: Diorama, detailed materials and lighting at original brightness and grade.
    {.quality = 3,
     .lights = kDioramaLights,
     .grade = 0,
     .ambient_particles = 1,
     .ambient_occlusion = 2,
     .rim_lighting = 2,
     .water_effects = 2,
     .scene_detail = 1,
     .depth_fog = 1,
     .surface_sheen = 1,
     .depth_of_field = 0,
     .bloom = 2,
     .modern_shadows = true,
     .modern_lighting = true,
     .diorama_details = true,
     .contact_shadows = 3,
     .pbr_micro_relief = 1,
     .spell_impact_fx = 1,
     .spell_particles = 1,
     .pbr_shading = 2,
     .combat_particles = 1,
     .status_aura_fx = 1,
     .battle_modern_fx = 1,
     .experimental_shadow_mode = 0,
     .experimental_spell_aura_mode = 0},
}};

void ApplyScenePresetExtendedFlags(Settings& s, const ScenePreset& p) noexcept
{
    s.modern_shadows = p.modern_shadows;
    s.modern_lighting = p.modern_lighting;
    s.diorama_details = p.diorama_details;
    s.radiance_all_lighting = p.radiance_all_lighting;
    s.contact_shadows = p.contact_shadows;
    s.pbr_micro_relief = p.pbr_micro_relief;
    s.spell_impact_fx = p.spell_impact_fx;
    s.spell_particles = p.spell_particles;
    s.pbr_shading = p.pbr_shading;
    s.combat_particles = p.combat_particles;
    s.status_aura_fx = p.status_aura_fx;
    s.battle_modern_fx = p.battle_modern_fx;
    s.experimental_pbr_mode = p.experimental_pbr_mode;
    s.experimental_shadow_mode = p.experimental_shadow_mode;
    s.experimental_spell_aura_mode = p.experimental_spell_aura_mode;
}

void SetScenePreset(Settings& s, int value)
{
    constexpr auto choices = std::span{kSceneChoices}.first<kScenePresets.size()>();
    const auto it = std::ranges::find(choices, value, &ChoiceOption::value);
    if (it == choices.end())
    {
        return;
    }
    const auto& p = kScenePresets[static_cast<std::size_t>(it - choices.begin())];
    s.radiance_cascades = p.quality;
    s.soft_shadows = p.quality;
    s.base_light = platform::gfx::kFullSceneryBrightness;
    if (p.quality != 0)
    {
        s.light_intensity = p.lights.intensity;
        s.light_reach = p.lights.reach;
        s.shadow_strength = p.lights.strength;
    }
    s.day_night_cycle = p.clock;
    s.weather = p.weather;
    s.color_grade = p.grade;
    s.ambient_particles = p.ambient_particles;
    s.ambient_occlusion = p.ambient_occlusion;
    s.rim_lighting = p.rim_lighting;
    s.water_effects = p.water_effects;
    s.scene_detail = p.scene_detail;
    s.depth_fog = p.depth_fog;
    s.surface_sheen = p.surface_sheen;
    s.depth_of_field = p.depth_of_field;
    s.bloom = p.bloom;
    ApplyScenePresetExtendedFlags(s, p);
}

bool MatchesScenePreset(const Settings& s, const ScenePreset& p, bool check_levels) noexcept
{
    const bool same_levels =
        !check_levels ||
        (s.light_intensity == p.lights.intensity &&
         s.base_light == platform::gfx::kFullSceneryBrightness && s.light_reach == p.lights.reach &&
         s.shadow_strength == p.lights.strength);
    const bool same_eye_candy =
        s.radiance_all_lighting == p.radiance_all_lighting &&
        s.contact_shadows == p.contact_shadows && s.pbr_micro_relief == p.pbr_micro_relief &&
        s.spell_impact_fx == p.spell_impact_fx && s.spell_particles == p.spell_particles &&
        s.pbr_shading == p.pbr_shading && s.combat_particles == p.combat_particles &&
        s.status_aura_fx == p.status_aura_fx && s.battle_modern_fx == p.battle_modern_fx &&
        s.experimental_pbr_mode == p.experimental_pbr_mode &&
        s.experimental_shadow_mode == p.experimental_shadow_mode &&
        s.experimental_spell_aura_mode == p.experimental_spell_aura_mode;
    const bool same_fx = s.ambient_particles == p.ambient_particles &&
                         s.ambient_occlusion == p.ambient_occlusion &&
                         s.rim_lighting == p.rim_lighting && s.water_effects == p.water_effects &&
                         s.scene_detail == p.scene_detail && s.depth_fog == p.depth_fog &&
                         s.surface_sheen == p.surface_sheen &&
                         s.depth_of_field == p.depth_of_field && s.bloom == p.bloom;
    return s.modern_shadows == p.modern_shadows && s.modern_lighting == p.modern_lighting &&
           s.diorama_details == p.diorama_details && same_levels && same_eye_candy && same_fx &&
           s.radiance_cascades == p.quality && s.soft_shadows == p.quality &&
           s.day_night_cycle == p.clock && s.weather == p.weather && s.color_grade == p.grade;
}

int GetScenePreset(const Settings& s)
{
    for (std::size_t i = 0; i < kScenePresets.size(); ++i)
    {
        if (MatchesScenePreset(s, kScenePresets[i], i != 0U))
        {
            return kSceneChoices[i].value;
        }
    }
    return kSceneChoices.back().value;
}

constexpr std::array<ChoiceOption, 5> kQualityChoices = {{
    {"off", "Off", 0},
    {"low", "Low", 1},
    {"medium", "Medium", 2},
    {"high", "High", 3},
    {"ultra", "Ultra", 4},
}};

constexpr std::array<ChoiceOption, 4> kIntensityChoices = {{
    {"off", "Off", 0},
    {"subtle", "Subtle", 1},
    {"balanced", "Balanced", 2},
    {"strong", "Strong", 3},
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
        .menu_tier = SettingTier::Basic,
        .label = "Scene Preset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .save_in_bulk = false,
        .help = "Choose lighting, atmosphere and battle effects together. Diorama focuses on the "
                "party and adds a filmic grade. Presets reset weather and time overrides.",
        .default_int = 0,
        .choices = kSceneChoices,
        .get_int = &GetScenePreset,
        .set_int = &SetScenePreset,
    },
    {
        .id = "video.diorama_details",
        .type = SettingType::Bool,
        .section = "video",
        .key = "diorama_details",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Diorama Details",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Smooth scenery while keeping sprite outlines sharp. Pick up light from the "
                "ground, keep menus bright and fit screen filters to your display.",
        .get_bool = &GetBoolField<&Settings::diorama_details>,
        .set_bool = &SetBoolField<&Settings::diorama_details>,
    },
    {
        .id = "video.day_night_cycle",
        .type = SettingType::Choice,
        .section = "video",
        .key = "day_night_cycle",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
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
        .menu_tier = SettingTier::Basic,
        .label = "Weather",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Choose outdoor weather. Changing Skies alternates rain and clear spells.",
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
        .menu_tier = SettingTier::Basic,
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
        .id = "video.depth_fog",
        .type = SettingType::Choice,
        .section = "video",
        .key = "depth_fog",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Depth Fog",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add soft distance fog across far terrain and backgrounds "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::depth_fog>,
        .set_int = &SetIntField<&Settings::depth_fog>,
    },
    {
        .id = "video.scene_detail",
        .type = SettingType::Choice,
        .section = "video",
        .key = "scene_detail",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Surface Detail",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Bring out fine texture on terrain and architecture "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::scene_detail>,
        .set_int = &SetIntField<&Settings::scene_detail>,
    },
    {
        .id = "video.surface_sheen",
        .type = SettingType::Choice,
        .section = "video",
        .key = "surface_sheen",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Surface Sheen",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add soft wet sheen highlights along terrain surfaces "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::surface_sheen>,
        .set_int = &SetIntField<&Settings::surface_sheen>,
    },
    {
        .id = "video.depth_of_field",
        .type = SettingType::Choice,
        .section = "video",
        .key = "depth_of_field",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Depth of Field",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soften scenery away from the party or battle target while keeping sprites "
                "and menus sharp.",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::depth_of_field>,
        .set_int = &SetIntField<&Settings::depth_of_field>,
    },
    {
        .id = "video.bloom",
        .type = SettingType::Choice,
        .section = "video",
        .key = "bloom",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Bloom",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add a soft glow around bright lights and spells "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::bloom>,
        .set_int = &SetIntField<&Settings::bloom>,
    },
    {
        .id = "video.radiance_cascades",
        .type = SettingType::Choice,
        .section = "video",
        .key = "radiance_cascades",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Radiance Cascades",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Real-time bounce lighting and soft glow from lamps, fire, and spells "
                "(off, low, medium, high, ultra)",
        .menu_help = "Real-time bounce lighting from lamps, fire, and spells (Low to Ultra).",
        .default_int = 0,
        .choices = kQualityChoices,
        .get_int = &GetIntField<&Settings::radiance_cascades>,
        .set_int = &SetIntField<&Settings::radiance_cascades>,
    },
    {
        .id = "video.radiance_all_lighting",
        .type = SettingType::Bool,
        .section = "video",
        .key = "radiance_all_lighting",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "All Spell Lights",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Let every bright spell, spark and beam light nearby surfaces when Radiance "
                "Cascades is on.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::radiance_all_lighting>,
        .set_bool = &SetBoolField<&Settings::radiance_all_lighting>,
    },
    {
        .id = "video.contact_shadows",
        .type = SettingType::Choice,
        .section = "video",
        .key = "contact_shadows",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Contact Shadows",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soft dark contact shadows under character and enemy feet "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::contact_shadows>,
        .set_int = &SetIntField<&Settings::contact_shadows>,
    },
    {
        .id = "video.hide_painted_shadows",
        .type = SettingType::Bool,
        .section = "video",
        .key = "hide_painted_shadows",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Hide Painted Shadows",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Remove the original sprite's painted ground shadow when Soft Shadows or Modern "
                "Shadows cast a real shadow.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::hide_painted_shadows>,
        .set_bool = &SetBoolField<&Settings::hide_painted_shadows>,
    },
    {
        .id = "video.pbr_micro_relief",
        .type = SettingType::Choice,
        .section = "video",
        .key = "pbr_micro_relief",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Raised Surface Detail",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add subtle surface texture depth to stone, wood, foliage, and terrain "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::pbr_micro_relief>,
        .set_int = &SetIntField<&Settings::pbr_micro_relief>,
    },
    {
        .id = "video.spell_impact_fx",
        .type = SettingType::Choice,
        .section = "video",
        .key = "spell_impact_fx",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Spell and Critical Hit Glow",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add a glow to spells, breath attacks and critical hits. Flash Reduction "
                "turns the glow off.",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::spell_impact_fx>,
        .set_int = &SetIntField<&Settings::spell_impact_fx>,
    },
    {
        .id = "video.spell_particles",
        .type = SettingType::Choice,
        .section = "video",
        .key = "spell_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Spell Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add embers, shards and sparks to spells as they start and land. Flash Reduction "
                "and Reduced Motion turn these particles off.",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::spell_particles>,
        .set_int = &SetIntField<&Settings::spell_particles>,
    },
    {
        .id = "video.modern_lighting",
        .type = SettingType::Bool,
        .section = "video",
        .key = "modern_lighting",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Modern World Lighting",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Enable indoor and world light sources, floor bounce, and 3D local lamp shading "
                "at original brightness without requiring Diorama Details.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::modern_lighting>,
        .set_bool = &SetBoolField<&Settings::modern_lighting>,
    },
    {
        .id = "video.modern_shadows",
        .type = SettingType::Bool,
        .section = "video",
        .key = "modern_shadows",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Modern Shadows",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Cast depth-aware 3D projected shadows from actors and scenery without enabling "
                "Diorama Details or darkening the scene.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::modern_shadows>,
        .set_bool = &SetBoolField<&Settings::modern_shadows>,
    },
    {
        .id = "video.soft_shadows",
        .type = SettingType::Choice,
        .section = "video",
        .key = "soft_shadows",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Soft Shadows",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help =
            "Soft shadows from actors, walls and models on Vulkan (off, low, medium, high, ultra)",
        .menu_help = "Cast shadows from actors and scenery. High and Ultra extend soft edges.",
        .default_int = 0,
        .choices = kQualityChoices,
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
        .default_int = kDefaultLightIntensity,
        .int_min = kMinLightPercent,
        .int_max = kMaxLightIntensity,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::light_intensity>,
        .set_int = &SetIntField<&Settings::light_intensity>,
    },
    {
        .id = "video.base_light",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "base_light",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Scenery Brightness",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Lower the light painted into the scenery to make lamps and spells stand out.",
        .menu_help =
            "At 100% the original scenery keeps its brightness. Characters and menus stay clear.",
        .default_int = platform::gfx::kFullSceneryBrightness,
        .int_min = platform::gfx::kMinSceneryBrightness,
        .int_max = platform::gfx::kFullSceneryBrightness,
        .int_step = 1,
        .unit = "%",
        .get_int = &GetIntField<&Settings::base_light>,
        .set_int = &SetIntField<&Settings::base_light>,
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
        .default_int = kDefaultLightReach,
        .int_min = kMinLightPercent,
        .int_max = kMaxLightReach,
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
        .menu_tier = SettingTier::Basic,
        .label = "Shadow Strength",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Darkness of projected sprite shadows",
        .default_int = kDefaultShadowStrength,
        .int_min = 0,
        .int_max = kMaxShadowStrength,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::shadow_strength>,
        .set_int = &SetIntField<&Settings::shadow_strength>,
    },
    {
        .id = "video.ambient_occlusion",
        .type = SettingType::Choice,
        .section = "video",
        .key = "ambient_occlusion",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Ambient Occlusion",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Darken corners and ground right beside characters and objects "
                "(off, low, medium, high, ultra).",
        .default_int = 0,
        .choices = kQualityChoices,
        .get_int = &GetIntField<&Settings::ambient_occlusion>,
        .set_int = &SetIntField<&Settings::ambient_occlusion>,
    },
    {
        .id = "video.rim_lighting",
        .type = SettingType::Choice,
        .section = "video",
        .key = "rim_lighting",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Rim Lighting",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Catch light on exposed edges of nearby sprites (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::rim_lighting>,
        .set_int = &SetIntField<&Settings::rim_lighting>,
    },
    {
        .id = "video.ambient_particles",
        .type = SettingType::Choice,
        .section = "video",
        .key = "ambient_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Ambient Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add drifting dust, leaves and sparks in selected areas "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::ambient_particles>,
        .set_int = &SetIntField<&Settings::ambient_particles>,
    },
    {
        .id = "video.water_effects",
        .type = SettingType::Choice,
        .section = "video",
        .key = "water_effects",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Water Effects",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add ripples and reflections at fishing spots, along the coast and at sea "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::water_effects>,
        .set_int = &SetIntField<&Settings::water_effects>,
    },
    {
        .id = "video.pbr_shading",
        .type = SettingType::Choice,
        .section = "video",
        .key = "pbr_shading",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Material Shading",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add richer surface shading with soft highlights and shadows while keeping the "
                "original art style (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::pbr_shading>,
        .set_int = &SetIntField<&Settings::pbr_shading>,
    },
    {
        .id = "video.combat_particles",
        .type = SettingType::Choice,
        .section = "video",
        .key = "combat_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Combat Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add sparks to hits and parries, and accents to heals and dragon shifts. "
                "Choose Spell Particles for spell casts and impacts.",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::combat_particles>,
        .set_int = &SetIntField<&Settings::combat_particles>,
    },
    {
        .id = "video.status_aura_fx",
        .type = SettingType::Choice,
        .section = "video",
        .key = "status_aura_fx",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Buff, Status & Dragon Auras",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Subtle sustained motes for buffs, debuffs, wards, stances, ailments, dragon "
                "forms, and Weretiger (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::status_aura_fx>,
        .set_int = &SetIntField<&Settings::status_aura_fx>,
    },
    {
        .id = "video.battle_modern_fx",
        .type = SettingType::Choice,
        .section = "video",
        .key = "battle_modern_fx",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Battle Highlights",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Light the active fighter, bring out spells and add a small ripple on impact.",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::battle_modern_fx>,
        .set_int = &SetIntField<&Settings::battle_modern_fx>,
    },
    {
        .id = "video.experimental_pbr_mode",
        .type = SettingType::Choice,
        .section = "video",
        .key = "experimental_pbr_mode",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Material Style",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Try alternate metallic and crystal sheen on armor, weapons, and minerals.",
        .default_int = 0,
        .choices = kExpPbrChoices,
        .get_int = &GetIntField<&Settings::experimental_pbr_mode>,
        .set_int = &SetIntField<&Settings::experimental_pbr_mode>,
    },
    {
        .id = "video.experimental_shadow_mode",
        .type = SettingType::Choice,
        .section = "video",
        .key = "experimental_shadow_mode",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Shadow Style",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Try deeper shadows, light beams or both. Ambient Particles adds drifting dust "
                "to beams in Diorama.",
        .default_int = 0,
        .choices = kExpShadowChoices,
        .get_int = &GetIntField<&Settings::experimental_shadow_mode>,
        .set_int = &SetIntField<&Settings::experimental_shadow_mode>,
    },
    {
        .id = "video.experimental_spell_aura_mode",
        .type = SettingType::Choice,
        .section = "video",
        .key = "experimental_spell_aura_mode",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Spell and Aura Style",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Try alternate prismatic light beams and dragon-crest halos during spells.",
        .default_int = 0,
        .choices = kExpSpellAuraChoices,
        .get_int = &GetIntField<&Settings::experimental_spell_aura_mode>,
        .set_int = &SetIntField<&Settings::experimental_spell_aura_mode>,
    },
    {
        .id = "video.display_effect",
        .type = SettingType::Choice,
        .section = "video",
        .key = "display_effect",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Display Effect",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Try a classic screen effect over the whole picture. Selective Glow and Cool "
                "Shadows affect only the scenery and characters.",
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
        .menu_tier = SettingTier::Basic,
        .label = "Texture Policy",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Which textures filtering and scaling apply to (smart, all, polys_only, or "
                "sprites_only)",
        .menu_help = "Smart Hybrid keeps UI fonts and 2D sprites crisp while filtering 3D terrain.",
        .default_int = static_cast<int>(platform::gfx::TexturePolicy::Smart),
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
        .help = "Choose whether to keep the classic PS1 dot-pattern shading or smooth color bands.",
        .default_int = static_cast<int>(platform::gfx::DitherMode::Deband),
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
        .help =
            "Use fuller 24-bit color instead of classic 15-bit PS1 color for smoother gradients",
        .default_bool = true,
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
        .help = "Reduce blocky color artifacts in pre-rendered movie cutscenes while keeping them "
                "sharp",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::chroma_smooth>,
        .set_bool = &SetBoolField<&Settings::chroma_smooth>,
    },
    {
        .id = "video.hdr",
        .type = SettingType::Choice,
        .section = "video",
        .key = "hdr",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "HDR Output",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Enable HDR output on compatible displays, falling back cleanly to standard color.",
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
        .menu_tier = SettingTier::Basic,
        .label = "HDR Peak Nits",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Brightest highlight level for your HDR display in nits (200 to 4000).",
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
        .menu_tier = SettingTier::Basic,
        .label = "HDR Paper White Nits",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Brightness level for menus and normal white areas in HDR (80 to 500).",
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
        .menu_tier = SettingTier::Basic,
        .label = "Tone Mapping",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Balance bright highlights and dark shadows for HDR or modern displays "
                "(none, reinhard, aces, agx, khronos_pbr_neutral).",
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
        .help = "Stops 3D walls and floors from wobbling or warping at higher resolutions.",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::precise_geometry>,
        .set_bool = &SetBoolField<&Settings::precise_geometry>,
    },
    {
        .id = "video.motion_interpolation",
        .type = SettingType::Choice,
        .section = "video",
        .key = "motion_interpolation",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Motion Smoothing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Smooth compatible field geometry between 30 Hz frames (off, standard, smooth, "
                "or fluid). Uses original poses at cuts and keeps game timing.",
        .default_int = static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth),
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
        .menu_tier = SettingTier::Basic,
        .label = "Flash Reduction",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soften full-screen white flashes",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::flash_reduction>,
        .set_bool = &SetBoolField<&Settings::flash_reduction>,
    },
    {
        .id = "video.reduced_motion",
        .type = SettingType::Bool,
        .section = "video",
        .key = "reduced_motion",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Reduced Motion",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Stop added shake, particles, lamp flicker and impact distortion. Keep the "
                "original battle animations and your motion smoothing setting.",
        .get_bool = &GetBoolField<&Settings::reduced_motion>,
        .set_bool = &SetBoolField<&Settings::reduced_motion>,
    },
    {
        .id = "video.hud_opacity",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "hud_opacity",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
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
        .menu_tier = SettingTier::Basic,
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
        .menu_tier = SettingTier::Basic,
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
        .menu_tier = SettingTier::Basic,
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
        .help = "Show the live PS1 texture memory sheet on screen (for debugging and modding)",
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
        .help = "Use Classic for the original game lettering or Modern for smooth BOF3 outlines. "
                "Pixel and Game HQ use the built-in bitmap alphabet.",
        .default_int = kModernUIFont,
        .choices = kUIFontChoices,
        .get_int = &GetIntField<&Settings::ui_font>,
        .set_int = &SetIntField<&Settings::ui_font>,
    },
    {
        .id = "ui.layout_style",
        .type = SettingType::Choice,
        .section = "ui",
        .key = "layout_style",
        .config_section = "display.hud",
        .config_key = "layout_style",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "UI Layout Style",
        .apply_mode = ApplyMode::Immediate,
        .help = "Choose Modern for a balanced safe-zone card, Compact for maximum game visibility, "
                "Handheld for Steam Deck ergonomics, or Classic for heritage BOF3 windows.",
        .default_int = kDefaultUILayoutStyle,
        .choices = kUILayoutStyleChoices,
        .get_int = &GetIntField<&Settings::layout_style>,
        .set_int = &SetIntField<&Settings::layout_style>,
    },
    {
        .id = "ui.theme_style",
        .type = SettingType::Choice,
        .section = "ui",
        .key = "theme_style",
        .config_section = "display.hud",
        .config_key = "theme_style",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "UI Theme",
        .apply_mode = ApplyMode::Immediate,
        .help = "Select a WCAG-compliant overlay palette. High Contrast raises text contrast to "
                "AAA (>= 7:1) with bold focus outlines. Active mod themes take precedence.",
        .default_int = kDefaultUIThemeStyle,
        .choices = kUIThemeStyleChoices,
        .get_int = &GetIntField<&Settings::theme_style>,
        .set_int = &SetIntField<&Settings::theme_style>,
    },
    {
        .id = "ui.motion_feel",
        .type = SettingType::Choice,
        .section = "ui",
        .key = "motion_feel",
        .config_section = "display.hud",
        .config_key = "motion_feel",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "UI Motion Feel",
        .apply_mode = ApplyMode::Immediate,
        .help = "Control overlay transition response with zero input lockout. Instant snaps in "
                "0ms, Crisp settles within 100ms, and Fluid uses interruptible damped springs.",
        .default_int = kDefaultUIMotionFeel,
        .choices = kUIMotionFeelChoices,
        .get_int = &GetIntField<&Settings::motion_feel>,
        .set_int = &SetIntField<&Settings::motion_feel>,
    },
    {
        .id = "video.ui_scale",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "ui_scale",
        .config_section = "display.hud",
        .config_key = "ui_scale",
        .menu_page = SettingPage::None,
        .menu_tier = SettingTier::Basic,
        .label = "UI Scale",
        .apply_mode = ApplyMode::Immediate,
        .save_in_bulk = false,
        .help = "Legacy combined UI scale migrated into horizontal, vertical, and font scales.",
        .default_int = kDefaultUIScalePercent,
        .int_min = kMinUIScalePercent,
        .int_max = kMaxUIScalePercent,
        .int_step = kUIScaleStepPercent,
        .unit = "%",
        .get_int = &GetIntField<&Settings::ui_scale_percent>,
        .set_int = &SetLegacyUIScalePercent,
        .normalize_int = &NormalizeUIScalePercent,
    },
    {
        .id = "video.ui_font_scale",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "ui_font_scale",
        .config_section = "display.hud",
        .config_key = "ui_font_scale",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Font Size",
        .apply_mode = ApplyMode::Immediate,
        .help = "Scale text size across all menu and overlay font modes.",
        .default_int = kDefaultUIScalePercent,
        .int_min = kMinUIScalePercent,
        .int_max = kMaxUIScalePercent,
        .int_step = kUIScaleStepPercent,
        .unit = "%",
        .get_int = &GetIntField<&Settings::ui_font_scale_percent>,
        .set_int = &SetIntField<&Settings::ui_font_scale_percent>,
        .normalize_int = &NormalizeUIScalePercent,
    },
    {
        .id = "video.ui_scale_x",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "ui_scale_x",
        .config_section = "display.hud",
        .config_key = "ui_scale_x",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Horizontal UI Scale",
        .apply_mode = ApplyMode::Immediate,
        .help = "Adjust horizontal panel width, padding, and spacing.",
        .default_int = kDefaultUIScalePercent,
        .int_min = kMinUIAxisScalePercent,
        .int_max = kMaxUIAxisScalePercent,
        .int_step = kUIScaleStepPercent,
        .has_hard_int_bounds = true,
        .hard_int_min = kHardMinUIAxisScalePercent,
        .hard_int_max = kHardMaxUIAxisScalePercent,
        .unit = "%",
        .get_int = &GetIntField<&Settings::ui_scale_x_percent>,
        .set_int = &SetIntField<&Settings::ui_scale_x_percent>,
        .normalize_int = &NormalizeUIAxisScalePercent,
    },
    {
        .id = "video.ui_scale_y",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "ui_scale_y",
        .config_section = "display.hud",
        .config_key = "ui_scale_y",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Vertical UI Scale",
        .apply_mode = ApplyMode::Immediate,
        .help = "Adjust vertical row height, padding, and spacing.",
        .default_int = kDefaultUIScalePercent,
        .int_min = kMinUIAxisScalePercent,
        .int_max = kMaxUIAxisScalePercent,
        .int_step = kUIScaleStepPercent,
        .has_hard_int_bounds = true,
        .hard_int_min = kHardMinUIAxisScalePercent,
        .hard_int_max = kHardMaxUIAxisScalePercent,
        .unit = "%",
        .get_int = &GetIntField<&Settings::ui_scale_y_percent>,
        .set_int = &SetIntField<&Settings::ui_scale_y_percent>,
        .normalize_int = &NormalizeUIAxisScalePercent,
    },
    {
        .id = "display.opening_movie",
        .type = SettingType::Choice,
        .section = "display",
        .key = "opening_movie",
        .config_section = "display.resolution",
        .config_key = "opening_movie",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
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

void ClearSceneVisualEffects(Settings& settings) noexcept
{
    // A Look replaces the previous scene and its inactive lighting sliders.
    SetScenePreset(settings, 0);
    settings.light_intensity = kDefaultLightIntensity;
    settings.light_reach = kDefaultLightReach;
    settings.shadow_strength = kDefaultShadowStrength;
}

std::span<const SettingSpec> SceneSettings() noexcept
{
    return kSceneSettings;
}

}
