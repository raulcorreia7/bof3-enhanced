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
constexpr std::array<ChoiceOption, 16> kSceneChoices = {{
    {"vanilla", "Vanilla", 0},
    {"crisp_hd", "Crisp HD", 1},
    {"hd2d", "2D HD", 2, "hd2d_warm"},
    {"hd2d_plus", "2D HD+", 3},
    {"hd2d_diorama", "HD-2D Diorama", 4},
    {"thunderstorm", "Thunderstorm", 5},
    {"chrysm_sanctum", "Chrysm Sanctum", 6},
    {"cinematic_gi", "Cinematic GI", 7},
    {"night", "Night", 8},
    {"dusk", "Golden Hour", 9},
    {"rainy", "Rainy Evening", 10},
    {"eye_candy", "Eye Candy (Remaster+)", 11},
    {"yoshikawa_hd2d", "Yoshikawa HD-2D (Experimental)", 12},
    {"modern_hd2d", "Modernized HD-2D & Battle", 13},
    {"experimental_remaster", "Experimental Remaster++ (Lab)", 14},
    {"custom", "Custom", 15},
}};
#else
constexpr std::array<ChoiceOption, 12> kSceneChoices = {{
    {"vanilla", "Vanilla", 0},
    {"crisp_hd", "Crisp HD", 1},
    {"hd2d", "2D HD", 2, "hd2d_warm"},
    {"hd2d_plus", "2D HD+", 3},
    {"hd2d_diorama", "HD-2D Diorama", 4},
    {"thunderstorm", "Thunderstorm", 5},
    {"chrysm_sanctum", "Chrysm Sanctum", 6},
    {"eye_candy", "Eye Candy (Remaster+)", 7},
    {"yoshikawa_hd2d", "Yoshikawa HD-2D (Experimental)", 8},
    {"modern_hd2d", "Modernized HD-2D & Battle", 9},
    {"experimental_remaster", "Experimental Remaster++ (Lab)", 10},
    {"custom", "Custom", 11},
}};
#endif

constexpr std::array<ChoiceOption, 4> kExpPbrChoices = {{
    {"off", "Standard (GGX Filtered)", 0},
    {"anisotropic_cel", "Anisotropic Cel-Metals & Cloth", 1},
    {"chrysm_iridescence", "Chrysm Thin-Film Iridescence", 2},
    {"hybrid_plus", "Hybrid Remaster++", 3},
}};

constexpr std::array<ChoiceOption, 4> kExpShadowChoices = {{
    {"off", "Standard (2.5D PCSS)", 0},
    {"raymarch_umbra", "Multi-Cone Sky-Tinted Raymarch", 1},
    {"emitter_volumetrics", "Retail Emitter Mie Volumetrics", 2},
    {"hybrid_plus", "Hybrid Remaster++", 3},
}};

constexpr std::array<ChoiceOption, 4> kExpSpellAuraChoices = {{
    {"off", "Standard (Subtle HD-2D)", 0},
    {"elemental_prism", "Elemental Spell Prism & Heat-Haze", 1},
    {"halo_ribbons", "Character Ground Halos & Beams++", 2},
    {"hybrid_plus", "Hybrid Remaster++", 3},
}};

constexpr std::array<ChoiceOption, 11> kClockChoices = {{
    {"off", "Off", 0},
    {"dawn", "Dawn", 1},
    {"day", "Noon", 2},
    {"dusk", "Dusk", 3},
    {"night", "Night", 4},
    {"fast", "5 min cycle", 5},
    {"slow", "20 min cycle", 6},
    {"golden", "Golden Hour", 7},
    {"blue_hour", "Blue Hour", 8},
    {"overcast", "Overcast", 9},
    {"blood_moon", "Blood Moon", 10},
}};

constexpr std::array<ChoiceOption, 9> kWeatherChoices = {{
    {"off", "Off", 0},
    {"fireflies", "Fireflies", 1},
    {"rain", "Rain", 2},
    {"snow", "Snow", 3},
    {"leaves", "Petals & Leaves", 4},
    {"storm", "Storm", 5},
    {"embers", "Embers / Ash", 6},
    {"sandstorm", "Sandstorm", 7},
    {"chrysm_motes", "Chrysm Motes", 8},
}};

constexpr std::array<ChoiceOption, 9> kGradeChoices = {{
    {"off", "Original", 0},
    {"gold", "Warm Amber", 1},
    {"cool", "Cool", 2},
    {"rich", "Rich Color", 3},
    {"pastel", "Pastel", 4},
    {"filmic_neutral", "Filmic Neutral", 5},
    {"vibrant_jrpg", "Vibrant JRPG", 6},
    {"twilight_noir", "Twilight Noir", 7},
    {"sepia_memory", "Sepia Memory", 8},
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

constexpr std::array<ChoiceOption, 5> kTonemapChoices = {{
    {"none", "None", 0},
    {"reinhard", "Reinhard", 1},
    {"aces", "ACES", 2},
    {"agx", "AgX", 3},
    {"khronos_pbr_neutral", "Khronos PBR Neutral", 4},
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
    int mist;
    int ambient_particles;
    int ambient_occlusion;
    int rim_lighting;
    int light_shafts;
    bool environment_light;
    int water_effects;
    int footstep_particles;
    int scene_detail;
    int depth_fog;
    int surface_sheen;
    int depth_of_field;
    int bloom;
    bool radiance_all_lighting = false;
    int contact_shadows = 0;
    int pbr_micro_relief = 0;
    int dynamic_caustics = 0;
    int spell_impact_fx = 0;
    int cinematic_vignette = 0;
    int sprite_lighting = 0;
    int spell_particles = 0;
    int spell_geometry_polish = 0;
    int gi_bounce = 0;
    int character_micro_fx = 0;
    int transition_polish = 0;
    int reactive_world_light = 0;
    int pbr_shading = 0;
    int shadow_maps = 0;
    int combat_particles = 0;
    int status_aura_fx = 0;
    int battle_modern_fx = 0;
    int experimental_pbr_mode = 0;
    int experimental_shadow_mode = 0;
    int experimental_spell_aura_mode = 0;
    int yoshikawa_style = 0;
};

#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
constexpr std::array<ScenePreset, 15> kScenePresets = {{
    // 0: Vanilla, all scene lighting and FX off.
    {0, 65, 80, 80, 0, 0, 0, 0, 0, 0, 0, 0, false, 0, 0, 0, 0, 0, 0, 0},
    // 1: Crisp HD, restrained in-world light sources with all extra FX off.
    {1, 50, 70, 60, 0, 0, 0, 0, 0, 0, 0, 0, false, 0, 0, 0, 0, 0, 0, 0},
    // 2: 2D HD, balanced lighting/shadows, AO, subtle rim lighting, and surface detail.
    {2, 50, 80, 75, 0, 0, 0, 0, 0, 2, 1, 0, false, 0, 0, 2, 0, 0, 0, 0},
    // 3: 2D HD+, high lighting/shadows, AO, rim lighting, light shafts, detail, and sheen.
    {3, 50, 80, 80,    0, 0, 0, 0, 0, 2, 1, 1, false, 0, 0, 2, 0,
     1, 0,  0,  false, 0, 0, 0, 0, 0, 0, 0, 0, 0,     0, 0, 1},
    // 4: HD-2D Diorama, golden hour with tilt-shift depth of field, depth fog, and bloom.
    {4, 55, 90, 85,    7, 0, 5, 2, 0, 4, 2, 2, true, 0, 0, 2, 2,
     0, 2,  1,  false, 0, 0, 0, 0, 0, 0, 0, 0, 0,    0, 0, 2},
    // 5: Thunderstorm, overcast storm with wet surface sheen, depth fog, and bloom.
    {3, 55, 95, 90, 9, 5, 7, 2, 0, 3, 2, 0, true, 0, 0, 2, 2, 2, 0, 1},
    // 6: Chrysm Sanctum, blue hour with chrysm motes, depth fog, sheen, DoF, and bloom.
    {4, 60, 100, 80, 8, 8, 6, 2, 2, 4, 2, 2, true, 0, 0, 2, 2, 2, 2, 1},
    // 7: Cinematic GI, energy-conserving GI + 20-minute solar day/night cycle.
    {3, 60, 95, 85, 6, 0, 3, 0, 0, 3, 0, 0, true, 0, 0, 2, 0, 0, 0, 0},
    // 8: Night, moonlit Oklab night + fireflies + soft mist.
    {3, 55, 90, 80, 4, 1, 0, 2, 0, 3, 0, 0, true, 0, 0, 2, 0, 0, 0, 0},
    // 9: Golden Hour, warm sunset + drifting petals & leaves.
    {3, 55, 90, 85, 7, 4, 1, 0, 0, 3, 0, 0, true, 0, 0, 2, 0, 0, 0, 0},
    // 10: Rainy Evening, twilight rain streaks + cool tone + mist.
    {3, 55, 85, 80, 3, 2, 2, 2, 0, 3, 0, 0, true, 0, 0, 2, 0, 0, 0, 0},
    // 11: Eye Candy (Remaster+), full opt-in lighting and polish with authentic palette.
    {2, 50, 80, 75,   0, 0, 0, 0, 0, 2, 1, 1, false, 0, 0, 2, 0,
     1, 0,  1,  true, 2, 2, 2, 2, 1, 0, 0, 0, 0,     1, 2, 1},
    // 12: Yoshikawa HD-2D (Experimental), warm cel-inked sprite lighting + multi-bounce GI.
    {3, 50, 80, 75, 0, 0, 0, 0, 0, 2, 1, 0, false, 0, 0, 0, 0, 0, 0, 1, true,
     2, 1,  0,  1,  0, 2, 2, 2, 2, 2, 2, 2, 0,     0, 0, 0, 0, 0, 0, 0, 2},
    // 13: Modernized HD-2D & Battle, subtle remastered PBR, shadow maps, particles, and auras.
    {3, 55, 85, 80, 0, 0, 0, 0, 0, 3, 2, 1, false, 0, 0, 2, 0, 1, 0, 1, true,
     2, 2,  1,  2,  1, 2, 2, 2, 2, 2, 2, 2, 2,     2, 2, 1, 2, 0, 0, 0, 2},
    // 14: Experimental Remaster++ (Lab), enables all alternative experimental paths.
    {3, 55, 85, 80, 0, 0, 0, 0, 0, 3, 2, 1, false, 0, 0, 2, 0, 1, 0, 1, true,
     2, 2,  1,  2,  1, 2, 2, 2, 2, 2, 2, 2, 2,     2, 2, 1, 2, 3, 3, 3, 3},
}};
#else
constexpr std::array<ScenePreset, 11> kScenePresets = {{
    // 0: Vanilla, all scene lighting and FX off.
    {0, 65, 80, 80, 0, 0, 0, 0, 0, 0, 0, 0, false, 0, 0, 0, 0, 0, 0, 0},
    // 1: Crisp HD, restrained in-world light sources with all extra FX off.
    {1, 50, 70, 60, 0, 0, 0, 0, 0, 0, 0, 0, false, 0, 0, 0, 0, 0, 0, 0},
    // 2: 2D HD, balanced lighting/shadows, AO, subtle rim lighting, and surface detail.
    {2, 50, 80, 75, 0, 0, 0, 0, 0, 2, 1, 0, false, 0, 0, 2, 0, 0, 0, 0},
    // 3: 2D HD+, high lighting/shadows, AO, rim lighting, light shafts, detail, and sheen.
    {3, 50, 80, 80,    0, 0, 0, 0, 0, 2, 1, 1, false, 0, 0, 2, 0,
     1, 0,  0,  false, 0, 0, 0, 0, 0, 0, 0, 0, 0,     0, 0, 1},
    // 4: HD-2D Diorama, golden hour with tilt-shift depth of field, depth fog, and bloom.
    {4, 55, 90, 85,    7, 0, 5, 2, 0, 4, 2, 2, true, 0, 0, 2, 2,
     0, 2,  1,  false, 0, 0, 0, 0, 0, 0, 0, 0, 0,    0, 0, 2},
    // 5: Thunderstorm, overcast storm with wet surface sheen, depth fog, and bloom.
    {3, 55, 95, 90, 9, 5, 7, 2, 0, 3, 2, 0, true, 0, 0, 2, 2, 2, 0, 1},
    // 6: Chrysm Sanctum, blue hour with chrysm motes, depth fog, sheen, DoF, and bloom.
    {4, 60, 100, 80, 8, 8, 6, 2, 2, 4, 2, 2, true, 0, 0, 2, 2, 2, 2, 1},
    // 7: Eye Candy (Remaster+), full opt-in lighting and polish with authentic palette.
    {2, 50, 80, 75,   0, 0, 0, 0, 0, 2, 1, 1, false, 0, 0, 2, 0,
     1, 0,  1,  true, 2, 2, 2, 2, 1, 0, 0, 0, 0,     1, 2, 1},
    // 8: Yoshikawa HD-2D (Experimental), warm cel-inked sprite lighting + multi-bounce GI.
    {3, 50, 80, 75, 0, 0, 0, 0, 0, 2, 1, 0, false, 0, 0, 0, 0, 0, 0, 1, true,
     2, 1,  0,  1,  0, 2, 2, 2, 2, 2, 2, 2, 0,     0, 0, 0, 0, 0, 0, 0, 2},
    // 9: Modernized HD-2D & Battle, subtle remastered PBR, shadow maps, particles, and auras.
    {3, 55, 85, 80, 0, 0, 0, 0, 0, 3, 2, 1, false, 0, 0, 2, 0, 1, 0, 1, true,
     2, 2,  1,  2,  1, 2, 2, 2, 2, 2, 2, 2, 2,     2, 2, 1, 2, 0, 0, 0, 2},
    // 10: Experimental Remaster++ (Lab), enables all alternative experimental paths.
    {3, 55, 85, 80, 0, 0, 0, 0, 0, 3, 2, 1, false, 0, 0, 2, 0, 1, 0, 1, true,
     2, 2,  1,  2,  1, 2, 2, 2, 2, 2, 2, 2, 2,     2, 2, 1, 2, 3, 3, 3, 3},
}};
#endif

void ApplyScenePresetExtendedFlags(Settings& s, const ScenePreset& p) noexcept
{
    s.radiance_all_lighting = p.radiance_all_lighting;
    s.contact_shadows = p.contact_shadows;
    s.pbr_micro_relief = p.pbr_micro_relief;
    s.dynamic_caustics = p.dynamic_caustics;
    s.spell_impact_fx = p.spell_impact_fx;
    s.cinematic_vignette = p.cinematic_vignette;
    s.sprite_lighting = p.sprite_lighting;
    s.spell_particles = p.spell_particles;
    s.spell_geometry_polish = p.spell_geometry_polish;
    s.gi_bounce = p.gi_bounce;
    s.character_micro_fx = p.character_micro_fx;
    s.transition_polish = p.transition_polish;
    s.reactive_world_light = p.reactive_world_light;
    s.pbr_shading = p.pbr_shading;
    s.shadow_maps = p.shadow_maps;
    s.combat_particles = p.combat_particles;
    s.status_aura_fx = p.status_aura_fx;
    s.battle_modern_fx = p.battle_modern_fx;
    s.experimental_pbr_mode = p.experimental_pbr_mode;
    s.experimental_shadow_mode = p.experimental_shadow_mode;
    s.experimental_spell_aura_mode = p.experimental_spell_aura_mode;
    s.yoshikawa_style = p.yoshikawa_style;
}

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
    if (value == 0)
    {
        s.area_atmospheres = false;
    }
    s.water_effects = p.water_effects;
    s.footstep_particles = p.footstep_particles;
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
        !check_levels || (s.light_intensity == p.intensity && s.light_reach == p.reach &&
                          s.shadow_strength == p.strength);
    const bool same_eye_candy =
        s.radiance_all_lighting == p.radiance_all_lighting &&
        s.contact_shadows == p.contact_shadows && s.pbr_micro_relief == p.pbr_micro_relief &&
        s.dynamic_caustics == p.dynamic_caustics && s.spell_impact_fx == p.spell_impact_fx &&
        s.cinematic_vignette == p.cinematic_vignette && s.sprite_lighting == p.sprite_lighting &&
        s.spell_particles == p.spell_particles &&
        s.spell_geometry_polish == p.spell_geometry_polish && s.gi_bounce == p.gi_bounce &&
        s.character_micro_fx == p.character_micro_fx &&
        s.transition_polish == p.transition_polish &&
        s.reactive_world_light == p.reactive_world_light && s.pbr_shading == p.pbr_shading &&
        s.shadow_maps == p.shadow_maps && s.combat_particles == p.combat_particles &&
        s.status_aura_fx == p.status_aura_fx && s.battle_modern_fx == p.battle_modern_fx &&
        s.experimental_pbr_mode == p.experimental_pbr_mode &&
        s.experimental_shadow_mode == p.experimental_shadow_mode &&
        s.experimental_spell_aura_mode == p.experimental_spell_aura_mode &&
        s.yoshikawa_style == p.yoshikawa_style;
    const bool same_fx =
        s.ambient_particles == p.ambient_particles && s.ambient_occlusion == p.ambient_occlusion &&
        s.rim_lighting == p.rim_lighting && s.light_shafts == p.light_shafts &&
        s.environment_light == p.environment_light && s.water_effects == p.water_effects &&
        s.footstep_particles == p.footstep_particles && s.scene_detail == p.scene_detail &&
        s.depth_fog == p.depth_fog && s.surface_sheen == p.surface_sheen &&
        s.depth_of_field == p.depth_of_field && s.bloom == p.bloom;
    return same_levels && same_eye_candy && same_fx && s.radiance_cascades == p.quality &&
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
        .menu_tier = SettingTier::Advanced,
        .label = "Scene Preset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .save_in_bulk = false,
#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
        .help = "Curated lighting and atmosphere preset (Vanilla, Crisp HD, 2D HD, 2D HD+, "
                "HD-2D Diorama, Thunderstorm, Chrysm Sanctum, Cinematic GI, Night, "
                "Golden Hour, Rainy Evening, Eye Candy (Remaster+), or Custom). "
                "Vanilla switches every effect off.",
#else
        .help = "Curated lighting and atmosphere preset (Vanilla, Crisp HD, 2D HD, 2D HD+, "
                "HD-2D Diorama, Thunderstorm, Chrysm Sanctum, Eye Candy (Remaster+), or Custom). "
                "Vanilla switches every effect off.",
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
        .type = SettingType::Choice,
        .section = "video",
        .key = "mist",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Drifting Mist",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add thin bands of moving mist outdoors (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::mist>,
        .set_int = &SetIntField<&Settings::mist>,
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
        .help = "Apply exponential atmospheric fog using linear scene depth "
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
        .help = "Add depth-normal Fresnel wet sheen highlights to terrain surfaces "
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
        .menu_tier = SettingTier::Advanced,
        .label = "Depth of Field",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Subtle HD-2D tilt-shift and Vogel bokeh depth of field using scene depth "
                "(off, subtle, balanced, strong).",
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
        .menu_tier = SettingTier::Advanced,
        .label = "HDR Bloom",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Karis-weighted Dual-Kawase bloom around bright light sources and spells "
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
        .menu_tier = SettingTier::Advanced,
        .label = "Radiance Cascades",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Local lighting from field and battle effects on Vulkan (off, low, medium, high, "
                "ultra)",
        .menu_help = "Scales radiance cascade density, reach and refinement from Low to Ultra.",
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
        .label = "Radiance All Lighting (Spells & FX)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Feed all luminous battle and field spells, sparks, beams, and FX into "
                "Radiance Cascades across every scene.",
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
        .label = "Sprite Ground Contact Shadows",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Ground-contact occlusion beneath character and enemy feet "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::contact_shadows>,
        .set_int = &SetIntField<&Settings::contact_shadows>,
    },
    {
        .id = "video.pbr_micro_relief",
        .type = SettingType::Choice,
        .section = "video",
        .key = "pbr_micro_relief",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Procedural Surface Micro-Relief",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "High-res luminance micro-normal relief for stone, wood, foliage, and terrain "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::pbr_micro_relief>,
        .set_int = &SetIntField<&Settings::pbr_micro_relief>,
    },
    {
        .id = "video.dynamic_caustics",
        .type = SettingType::Choice,
        .section = "video",
        .key = "dynamic_caustics",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Dynamic Water Caustics & Glint",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Animated water caustics and crystal or metallic specular shimmer "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::dynamic_caustics>,
        .set_int = &SetIntField<&Settings::dynamic_caustics>,
    },
    {
        .id = "video.spell_impact_fx",
        .type = SettingType::Choice,
        .section = "video",
        .key = "spell_impact_fx",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Spell & Crit Energy Shimmer",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Radial spell, breath, and crit glow lift on the 3D scene; automatically muted "
                "when Flash Reduction is enabled (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::spell_impact_fx>,
        .set_int = &SetIntField<&Settings::spell_impact_fx>,
    },
    {
        .id = "video.cinematic_vignette",
        .type = SettingType::Choice,
        .section = "video",
        .key = "cinematic_vignette",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Cinematic Lens Polish",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Subtle pre-UI optical vignette and filmic micro-contrast "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::cinematic_vignette>,
        .set_int = &SetIntField<&Settings::cinematic_vignette>,
    },
    {
        .id = "video.sprite_lighting",
        .type = SettingType::Choice,
        .section = "video",
        .key = "sprite_lighting",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Cel-Inked Sprite Lighting",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "2.5D cylindrical sprite lighting with strict dark-ink linework preservation "
                "and directional drop-shadows (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::sprite_lighting>,
        .set_int = &SetIntField<&Settings::sprite_lighting>,
    },
    {
        .id = "video.spell_particles",
        .type = SettingType::Choice,
        .section = "video",
        .key = "spell_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Elemental Spell Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Procedural elemental embers, frost shards, arcane sparks, and holy motes "
                "during battle spells; muted when Flash Reduction is active.",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::spell_particles>,
        .set_int = &SetIntField<&Settings::spell_particles>,
    },
    {
        .id = "video.spell_geometry_polish",
        .type = SettingType::Choice,
        .section = "video",
        .key = "spell_geometry_polish",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Spell Ribbon & Beam Polish",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Sub-pixel feathering and crystalline shimmer on battle spell polygons; "
                "muted when Flash Reduction is active.",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::spell_geometry_polish>,
        .set_int = &SetIntField<&Settings::spell_geometry_polish>,
    },
    {
        .id = "video.gi_bounce",
        .type = SettingType::Choice,
        .section = "video",
        .key = "gi_bounce",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Multi-Bounce Albedo GI",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Two-ring indirect color bleeding and contact-hardening penumbra shadows "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::gi_bounce>,
        .set_int = &SetIntField<&Settings::gi_bounce>,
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
        .type = SettingType::Choice,
        .section = "video",
        .key = "ambient_occlusion",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Ambient Occlusion",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shade creases and ground near sprites using screen-space coverage "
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
        .id = "video.light_shafts",
        .type = SettingType::Choice,
        .section = "video",
        .key = "light_shafts",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Light Shafts",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Draw short rays through gaps around bright light sources "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::light_shafts>,
        .set_int = &SetIntField<&Settings::light_shafts>,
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
        .id = "video.area_atmospheres",
        .type = SettingType::Bool,
        .section = "video",
        .key = "area_atmospheres",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Area Atmospheres (Experimental)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Apply experimental built-in per-area lighting, weather, and fog presets (disabled "
                "unless built with -DENHANCED_EXPERIMENTAL_BUILTIN_ATMOSPHERES=ON). Mod overrides "
                "still apply.",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::area_atmospheres>,
        .set_bool = &SetBoolField<&Settings::area_atmospheres>,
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
        .help = "Add ripples, reflections and caustics in fishing areas "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::water_effects>,
        .set_int = &SetIntField<&Settings::water_effects>,
    },
    {
        .id = "video.footstep_particles",
        .type = SettingType::Choice,
        .section = "video",
        .key = "footstep_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Footstep Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Kick up leaves or dust while walking in selected areas "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::footstep_particles>,
        .set_int = &SetIntField<&Settings::footstep_particles>,
    },
    {
        .id = "video.character_micro_fx",
        .type = SettingType::Choice,
        .section = "video",
        .key = "character_micro_fx",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Character Micro FX",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Subtle jewel-tone sprite highlight glints, breathing rim sheen, and micro motes "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::character_micro_fx>,
        .set_int = &SetIntField<&Settings::character_micro_fx>,
    },
    {
        .id = "video.yoshikawa_style",
        .type = SettingType::Choice,
        .section = "video",
        .key = "yoshikawa_style",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Yoshikawa Gouache & Ink Style",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Apply Tatsuya Yoshikawa sepia-ink preservation, warm gouache midtone richness, "
                "cool cerulean watercolor shadow wash, and painted spell harmony where applicable "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::yoshikawa_style>,
        .set_int = &SetIntField<&Settings::yoshikawa_style>,
    },
    {
        .id = "video.transition_polish",
        .type = SettingType::Choice,
        .section = "video",
        .key = "transition_polish",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Transition Polish",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Smooth fade easing, sub-5-bit debanding, and highlight damping during transitions "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::transition_polish>,
        .set_int = &SetIntField<&Settings::transition_polish>,
    },
    {
        .id = "video.reactive_world_light",
        .type = SettingType::Choice,
        .section = "video",
        .key = "reactive_world_light",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Reactive World Light",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Subtle breathing light, player-proximity sprite fill, and drifting godrays "
                "(off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::reactive_world_light>,
        .set_int = &SetIntField<&Settings::reactive_world_light>,
    },
    {
        .id = "video.pbr_shading",
        .type = SettingType::Choice,
        .section = "video",
        .key = "pbr_shading",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "PBR Microfacet & Normals",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Cook-Torrance GGX shading with Kaplanyan specular filtering, warm gouache key, "
                "cool wash shadows, and sepia-ink preservation (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::pbr_shading>,
        .set_int = &SetIntField<&Settings::pbr_shading>,
    },
    {
        .id = "video.shadow_maps",
        .type = SettingType::Choice,
        .section = "video",
        .key = "shadow_maps",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "2.5D Depth & Light Shadow Maps",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "View-depth height occlusion, contact-hardening penumbra, and radial point-light "
                "shadows (off, subtle, balanced, strong).",
        .default_int = 0,
        .choices = kIntensityChoices,
        .get_int = &GetIntField<&Settings::shadow_maps>,
        .set_int = &SetIntField<&Settings::shadow_maps>,
    },
    {
        .id = "video.combat_particles",
        .type = SettingType::Choice,
        .section = "video",
        .key = "combat_particles",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Combat & Ability Particles",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Oklab-blended directional sparks, elemental spell bursts, parries, heals, "
                "defeats, and dragon shifts (off, subtle, balanced, strong).",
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
        .label = "Modernized Battle Presentation",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle arena light sources, active-turn ground pool, spell contrast focus, "
                "and subtle impact waves (off, subtle, balanced, strong).",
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
        .label = "Experimental PBR Path",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Select alternative experimental PBR shading path with BoF3 Chrysm mineral "
                "interference and Yoshikawa gouache cel-metals (off, anisotropic_cel, "
                "chrysm_iridescence, hybrid_plus).",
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
        .menu_tier = SettingTier::Advanced,
        .label = "Experimental Shadow Path",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Select alternative experimental cerulean sky-wash shadow and emitter volumetric "
                "path (off, raymarch_umbra, emitter_volumetrics, hybrid_plus).",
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
        .label = "Experimental Spell & Aura Path",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Select alternative experimental spell prism and 8-fold Dragon crest halo path "
                "with archetype-aware beams (off, elemental_prism, halo_ribbons, hybrid_plus).",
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
        .help = "Tone mapping curve applied before swapchain encoding (none, reinhard, aces, agx, "
                "khronos_pbr_neutral).",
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
