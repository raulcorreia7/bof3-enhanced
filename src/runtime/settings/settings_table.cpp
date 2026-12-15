#include "runtime/settings/settings_table.h"

#if BOF3_FEATURE_CHEATS
#include "features/cheats/cheats.h"
#endif
#if BOF3_FEATURE_VIDEO_FILTERS || BOF3_FEATURE_HUD
#include "base/math.h"
#endif
#include "runtime/machine.h"
#include "runtime/settings/options.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#if BOF3_FEATURE_FAST_FORWARD
#include <utility>
#endif
#include <vector>

namespace engine
{
namespace
{

template <bool Settings::* Field> bool GetBoolField(const Settings& s)
{
    return s.*Field;
}

template <bool Settings::* Field> void SetBoolField(Settings& s, bool v)
{
    s.*Field = v;
}

template <int Settings::* Field> int GetIntField(const Settings& s)
{
    return s.*Field;
}

template <int Settings::* Field> void SetIntField(Settings& s, int v)
{
    s.*Field = v;
}

// Choice values in the table stay ints; the rng_mode field itself is typed.
int GetRngModeField(const Settings& s)
{
    return static_cast<int>(s.rng_mode);
}

void SetRngModeField(Settings& s, int v)
{
    switch (v)
    {
    case static_cast<int>(machine::RngMode::Permuted):
        s.rng_mode = machine::RngMode::Permuted;
        break;
    case static_cast<int>(machine::RngMode::XoshiroMix):
        s.rng_mode = machine::RngMode::XoshiroMix;
        break;
    default:
        s.rng_mode = machine::RngMode::Original;
        break;
    }
}

template <unsigned Settings::* Field> int GetUIntField(const Settings& s)
{
    return static_cast<int>(s.*Field);
}

template <unsigned Settings::* Field> void SetUIntField(Settings& s, int v)
{
    s.*Field = v > 0 ? static_cast<unsigned>(v) : 0U;
}

template <float Settings::* Field> float GetFloatField(const Settings& s)
{
    return s.*Field;
}

template <float Settings::* Field> void SetFloatField(Settings& s, float v)
{
    s.*Field = v;
}

template <std::string Settings::* Field> std::string GetStrField(const Settings& s)
{
    return s.*Field;
}

template <std::string Settings::* Field> void SetStrField(Settings& s, std::string_view v)
{
    s.*Field = std::string(v);
}

template <std::size_t Slot> std::string GetRadialSlot(const Settings& s)
{
    return s.radial_slots[Slot];
}

template <std::size_t Slot> void SetRadialSlot(Settings& s, std::string_view v)
{
    s.radial_slots[Slot] = std::string(v);
}

template <std::filesystem::path Settings::* Field> std::string GetPathField(const Settings& s)
{
    return (s.*Field).generic_string();
}

template <std::filesystem::path Settings::* Field>
void SetPathField(Settings& s, std::string_view v)
{
    s.*Field = std::filesystem::path(v);
}

#if BOF3_FEATURE_CHEATS
template <bool CheatSettings::* Field> bool GetCheatBool(const Settings& s)
{
    return s.cheats.*Field;
}

template <bool CheatSettings::* Field> void SetCheatBool(Settings& s, bool v)
{
    s.cheats.*Field = v;
}

template <int CheatSettings::* Field> int GetCheatInt(const Settings& s)
{
    return s.cheats.*Field;
}

template <int CheatSettings::* Field> void SetCheatInt(Settings& s, int v)
{
    s.cheats.*Field = ClampCheatMultiplier(v);
}

template <int CheatSettings::* Field> void SetCheatValue(Settings& s, int v)
{
    s.cheats.*Field = v;
}
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
int GetLinearFilterInt(const Settings& s)
{
    return s.linear_filter ? 1 : 0;
}

void SetLinearFilterInt(Settings& s, int v)
{
    s.linear_filter = (v != 0);
}
#endif

#if BOF3_FEATURE_FAST_FORWARD
int GetFastForwardModeInt(const Settings& s)
{
    return s.fast_forward_toggle ? 1 : 0;
}

void SetFastForwardModeInt(Settings& s, int v)
{
    s.fast_forward_toggle = (v != 0);
}
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
int NormalizeInternalRes(std::int64_t raw)
{
    return static_cast<int>(
        core::Clamp<std::int64_t>(raw, 0, static_cast<std::int64_t>(kMaxInternalResSetting)));
}
#endif

int NormalizePositive(std::int64_t raw)
{
    return raw > 0 ? static_cast<int>(raw) : 0;
}

#if BOF3_FEATURE_HUD
int NormalizeHudMode(std::int64_t raw)
{
    constexpr std::int64_t kMaxMetricsHudMode = 2;
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kMaxMetricsHudMode));
}

int NormalizeHudOpacity(std::int64_t raw)
{
    constexpr std::int64_t kMaxHudOpacity = 100;
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kMaxHudOpacity));
}
#endif

#if BOF3_FEATURE_FAST_FORWARD
int NormalizeFastForwardSpeedValue(std::int64_t value)
{
    constexpr unsigned kSpeed2x = 2U;
    constexpr unsigned kSpeed3x = 3U;
    constexpr unsigned kSpeed4x = 4U;
    constexpr unsigned kSpeed8x = 8U;
    constexpr unsigned kSpeed16x = 16U;
    constexpr std::int64_t kSpeed4xMax = 6;
    constexpr std::int64_t kSpeed8xMax = 12;
    constexpr std::int64_t kSpeed16xMax = 24;
    if (value <= 0)
    {
        return static_cast<int>(kUncappedFastForwardSpeed);
    }
    if (std::cmp_less_equal(value, kSpeed2x))
    {
        return static_cast<int>(kSpeed2x);
    }
    if (std::cmp_equal(value, kSpeed3x))
    {
        return static_cast<int>(kSpeed3x);
    }
    if (value <= kSpeed4xMax)
    {
        return static_cast<int>(kSpeed4x);
    }
    if (value <= kSpeed8xMax)
    {
        return static_cast<int>(kSpeed8x);
    }
    if (value <= kSpeed16xMax)
    {
        return static_cast<int>(kSpeed16x);
    }
    return static_cast<int>(kMaxFastForwardSpeed);
}
#endif

#if BOF3_FEATURE_CHEATS
int NormalizeCheatMult(std::int64_t raw)
{
    return ClampCheatMultiplier(static_cast<int>(raw));
}
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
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
#endif

#if BOF3_FEATURE_WIDESCREEN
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
#endif

struct LookPresetSpec
{
    LookPreset preset;
    unsigned internal_res = 1U;
    std::optional<int> aspect_mode = kDefaultAspectMode;
    int aa_mode = 0;
    int texture_scale = 0;
    int texture_scale_algo = 0;
    int tex_3d_filter = 0;
    int present_shader = 1;
    int post_aa_mode = 0;
    int display_effect = 0;
    int dither_mode = 0;
    bool color_24bit = false;
    bool chroma_smooth = false;
    bool linear_filter = false;
    std::optional<int> widescreen_mode = std::nullopt;
    int texture_policy = 0;
    std::optional<bool> precise_geometry = std::nullopt;
    std::optional<bool> motion_interpolation = std::nullopt;
    std::optional<int> vsync_mode = std::nullopt;
    std::optional<bool> rewind_enabled = std::nullopt;
};

constexpr std::array<LookPresetSpec, 11> kLookPresets = {{
    {LookPreset::Faithful, 1U, 4, 0, 0, 0, 0, 1, 0, 0, 0, false, false, false},
    {
        .preset = LookPreset::Performance,
        .internal_res = 1U,
        .aspect_mode = 0,
        .present_shader = 1,
#if BOF3_FEATURE_WIDESCREEN
        .widescreen_mode = 0,
#endif
        .precise_geometry = false,
        .motion_interpolation = false,
        .rewind_enabled = false,
    },
    {LookPreset::Crisp, 4U, 0, 1, 0, 0, 3, 4, 0, 0, 1, true, true, false},
    {LookPreset::Smooth, 4U, 0, 0, 2, 2, 2, 5, 2, 0, 3, true, true, true},
    {LookPreset::Crt, 2U, 0, 0, 0, 0, 0, 0, 0, 2, 0, false, true, true},
    {
        .preset = LookPreset::HdLight,
        .internal_res = 2U,
        .aspect_mode = 0,
        .texture_scale = 2,
        .texture_scale_algo = 1,
        .tex_3d_filter = 2,
        .present_shader = 0,
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = 4,
        .texture_policy = 1,
        .motion_interpolation = false,
        .vsync_mode = 1,
    },
    {
        .preset = LookPreset::ModernHd,
        .internal_res = 2U,
        .aspect_mode = 0,
        .texture_scale = 2,
        .texture_scale_algo = 4,
        .tex_3d_filter = 3,
        .present_shader = 0,
        .post_aa_mode = 1,
        .dither_mode = 3,
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = 4,
        .motion_interpolation = true,
        .vsync_mode = 1,
    },
    {
        .preset = LookPreset::GlowHd,
        .internal_res = 4U,
        .aspect_mode = 0,
        .aa_mode = 1,
        .texture_scale = 2,
        .tex_3d_filter = 2,
        .present_shader = 4,
        .display_effect = 7,
        .dither_mode = 3,
        .color_24bit = true,
        .chroma_smooth = true,
        .widescreen_mode = 4,
        .motion_interpolation = true,
        .vsync_mode = 1,
    },
    {
        .preset = LookPreset::Recommended,
        .internal_res = 0U,
        .aspect_mode = std::nullopt,
        .aa_mode = 1,
        .present_shader = 0,
        .color_24bit = true,
        .chroma_smooth = true,
    },
    {
        .preset = LookPreset::SteamDeck,
        .internal_res = 2U,
#if BOF3_FEATURE_WIDESCREEN
        .aspect_mode = 0,
#else
        .aspect_mode = std::nullopt,
#endif
        .present_shader = 0,
        .color_24bit = true,
        .chroma_smooth = true,
#if BOF3_FEATURE_WIDESCREEN
        .widescreen_mode = 1,
#endif
    },
    {
        .preset = LookPreset::VanillaPlus,
        .internal_res = 2U,
        .aspect_mode = std::nullopt,
        .present_shader = 0,
    },
}};

#if BOF3_FEATURE_VIDEO_FILTERS
constexpr std::array<ChoiceOption, 2> kFilterChoices = {{
    {"nearest", "Nearest", 0},
    {"bilinear", "Bilinear", 1},
}};

#if BOF3_FEATURE_CHEATS
constexpr std::array<ChoiceOption, 4> kLearnRateChoices = {{
    {"retail", "Retail", 0},
    {"smooth", "Smooth", 1},
    {"double", "2x", 2},
    {"guaranteed", "Guaranteed", 3},
}};
constexpr std::array<ChoiceOption, 5> kStealRateChoices = {{
    {"retail", "Retail", 0},
    {"pity", "Pity", 1},
    {"double", "2x", 2},
    {"triple", "3x", 3},
    {"guaranteed", "Guaranteed", 4},
}};
constexpr std::array<ChoiceOption, 3> kEscapeRateChoices = {{
    {"retail", "Retail", 0},
    {"double", "2x", 1},
    {"guaranteed", "Guaranteed", 2},
}};
constexpr std::array<ChoiceOption, 3> kMasterPenaltyChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"none", "None", 2},
}};
constexpr std::array<ChoiceOption, 3> kMasterLevelChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"one", "1 Level", 2},
}};
constexpr std::array<ChoiceOption, 4> kRecoveryChoices = {{
    {"off", "Off", 0},
    {"cleanse", "Cleanse", 1},
    {"revive", "Cleanse + Revive", 2},
    {"full", "Full HP/AP", 3},
}};
constexpr std::array<ChoiceOption, 4> kStepRegenChoices = {{
    {"off", "Off", 0},
    {"light", "Light", 1},
    {"medium", "Medium", 2},
    {"strong", "Strong", 3},
}};
constexpr std::array<ChoiceOption, 4> kFishingTensionChoices = {{
    {"retail", "Retail", 0},
    {"forgiving", "Forgiving", 1},
    {"relaxed", "Relaxed", 2},
    {"no_snap", "No Snap", 3},
}};
constexpr std::array<ChoiceOption, 3> kDesertWaterChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"none", "None", 2},
}};
#endif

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

#if BOF3_FEATURE_FSR1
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
#else
constexpr std::array<ChoiceOption, 7> kOutputFilterChoices = {{
    {"sharp_bilinear", "Sharp Bilinear", 0},
    {"nearest", "Nearest", 1},
    {"bilinear", "Bilinear", 2},
    {"bicubic", "Bicubic", 3},
    {"pixel_art_aa", "Pixel Art AA", 4},
    {"lanczos", "Lanczos", 5},
    {"cas", "Sharpen (CAS)", 6},
}};
#endif

constexpr std::array<ChoiceOption, 4> kTexFilterChoices = {{
    {"nearest", "Nearest", 0},
    {"bilinear", "Bilinear", 1},
    {"sharp_bilinear", "Sharp Bilinear", 2},
    {"pixel_art_aa", "Pixel Art AA", 3},
}};
#endif

#if BOF3_FEATURE_TEXTURE_SCALE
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
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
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
#endif

constexpr std::array<ChoiceOption, 3> kVsyncChoices = {{
    {"auto", "Auto", 0},
    {"off", "Off", 1},
    {"on", "On", 2},
}};

#if BOF3_FEATURE_HUD
constexpr std::array<ChoiceOption, 3> kMetricsHudChoices = {{
    {"0", "Off", 0},
    {"1", "Simple", 1},
    {"2", "Detailed", 2},
}};

constexpr std::array<ChoiceOption, 4> kHudCornerChoices = {{
    {"top_left", "Top Left", 0},
    {"top_right", "Top Right", 1},
    {"bottom_left", "Bottom Left", 2},
    {"bottom_right", "Bottom Right", 3},
}};
#endif

#if BOF3_FEATURE_AUDIO_FILTERS
constexpr std::array<ChoiceOption, 3> kAudioCharacterChoices = {{
    {"off", "Off", 0},
    {"warm", "Warm", 1},
    {"clear", "Clear", 2},
}};
#endif

constexpr std::array<ChoiceOption, 3> kAudioLatencyChoices = {{
    {"low", "Low (25 ms)", 0},
    {"balanced", "Balanced (35 ms)", 1},
    {"safe", "Safe (50 ms)", 2},
}};

#if BOF3_FEATURE_FAST_FORWARD
constexpr std::array<ChoiceOption, 7> kFastForwardSpeedChoices = {{
    {"2", "2x", 2},
    {"3", "3x", 3},
    {"4", "4x", 4},
    {"8", "8x", 8},
    {"16", "16x", 16},
    {"32", "32x", 32},
    {"0", "Max", 0},
}};

constexpr std::array<ChoiceOption, 2> kFastForwardModeChoices = {{
    {"hold", "Hold", 0},
    {"toggle", "Toggle", 1},
}};
#endif

#if BOF3_FEATURE_FAST_STORY
constexpr std::array<ChoiceOption, 4> kMessageSpeedChoices = {{
    {"1", "1x", 1},
    {"2", "2x", 2},
    {"4", "4x", 4},
    {"instant", "Instant", kInstantMessageSpeed},
}};
#endif

constexpr std::array<ChoiceOption, 3> kRngChoices = {{
    {"original", "Original", 0},
    {"permuted", "PCG Mix", 1},
    {"xoshiro", "Xoshiro Mix", 2},
}};

constexpr std::array<ChoiceOption, 4> kGlyphStyleChoices = {{
    {"auto", "Auto", 0},
    {"playstation", "PlayStation", 1},
    {"xbox", "Xbox", 2},
    {"switch", "Switch", 3},
}};

constexpr auto kSettingsTable = std::to_array<SettingSpec>({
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
#if BOF3_FEATURE_VIDEO_FILTERS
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
#endif
#if BOF3_FEATURE_WIDESCREEN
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
#endif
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
#if BOF3_FEATURE_HUD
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
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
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
#if BOF3_FEATURE_FSR1
        .help = "Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, "
                "lanczos, cas, or fsr1)",
#else
        .help = "Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, "
                "lanczos, or cas)",
#endif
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
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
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
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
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
#endif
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
#if BOF3_FEATURE_HUD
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
#endif
#if BOF3_FEATURE_INPUT_DISPLAY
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
#endif
#if BOF3_FEATURE_HUD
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
#endif
#if BOF3_FEATURE_HUD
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
#endif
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
        .id = "audio.volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Master Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Master output volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::volume>,
        .set_float = &SetFloatField<&Settings::volume>,
    },
    {
        .id = "audio.music_volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "music_volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Music Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Music (BGM / XA) volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::music_volume>,
        .set_float = &SetFloatField<&Settings::music_volume>,
    },
    {
        .id = "audio.sfx_volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "sfx_volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Effects Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Sound effects volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::sfx_volume>,
        .set_float = &SetFloatField<&Settings::sfx_volume>,
    },
    {
        .id = "audio.muted",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "muted",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Mute",
        .apply_mode = ApplyMode::Immediate,
        .help = "Silence all audio output",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::muted>,
        .set_bool = &SetBoolField<&Settings::muted>,
    },
    {
        .id = "audio.latency",
        .type = SettingType::Choice,
        .section = "audio",
        .key = "latency",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Latency Target",
        .apply_mode = ApplyMode::Immediate,
        .help = "Audio output buffer latency target",
        .default_int = 1,
        .choices = kAudioLatencyChoices,
        .get_int = &GetIntField<&Settings::audio_latency_mode>,
        .set_int = &SetIntField<&Settings::audio_latency_mode>,
    },
#if BOF3_FEATURE_AUDIO_FILTERS
    {
        .id = "audio.low_pass",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "low_pass",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Low-Pass Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Gentle analog-style low-pass filter on audio output",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::audio_low_pass>,
        .set_bool = &SetBoolField<&Settings::audio_low_pass>,
    },
    {
        .id = "audio.character",
        .type = SettingType::Choice,
        .section = "audio",
        .key = "character",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Sound Character",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Warm softens treble, Clear brings out detail (off, warm, or clear)",
        .default_int = 0,
        .choices = kAudioCharacterChoices,
        .get_int = &GetIntField<&Settings::audio_character>,
        .set_int = &SetIntField<&Settings::audio_character>,
    },
#endif
    {
        .id = "audio.device",
        .type = SettingType::String,
        .section = "audio",
        .key = "device",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Output Device",
        .apply_mode = ApplyMode::Immediate,
        .help = "Audio playback device name (empty uses system default)",
        .has_dynamic_choices = true,
        .get_string = &GetStrField<&Settings::audio_device>,
        .set_string = &SetStrField<&Settings::audio_device>,
    },
    {
        .id = "audio.mute_output",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "mute_output",
        .cli_flag = "--mute-audio",
        .cli_usage = "--mute-audio",
        .cli_group = "Settings",
        .menu_page = SettingPage::Developer,
        .menu_tier = SettingTier::Basic,
        .label = "Mute System Audio Output",
        .apply_mode = ApplyMode::Immediate,
        .help = "Mute system audio output while still running the SPU mixer and --audio-out "
                "([audio] mute_output)",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_output>,
        .set_bool = &SetBoolField<&Settings::mute_output>,
    },
    {
        .id = "audio.mute_on_focus_loss",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "mute_on_focus_loss",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Mute When Unfocused",
        .apply_mode = ApplyMode::Immediate,
        .help = "Mute audio when the window loses focus",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_on_focus_loss>,
        .set_bool = &SetBoolField<&Settings::mute_on_focus_loss>,
    },
    {
        .id = "audio.pause_on_focus_loss",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "pause_on_focus_loss",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Pause When Unfocused",
        .apply_mode = ApplyMode::Immediate,
        .help = "Pause simulation when the window loses focus",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::pause_on_focus_loss>,
        .set_bool = &SetBoolField<&Settings::pause_on_focus_loss>,
    },
#if BOF3_FEATURE_FAST_FORWARD
    {
        .id = "qol.fast_forward_speed",
        .type = SettingType::Choice,
        .section = "qol",
        .key = "fast_forward_speed",
        .alias_id = "gameplay.fast_forward_speed",
        .alias_section = "gameplay",
        .alias_key = "fast_forward_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Fast-Forward Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Fast-forward speed multiplier (2, 3, 4, 8, 16, 32, or 0 for uncapped)",
        .default_int = static_cast<int>(kDefaultFastForwardSpeed),
        .choices = kFastForwardSpeedChoices,
        .get_int = &GetUIntField<&Settings::fast_forward_speed>,
        .set_int = &SetUIntField<&Settings::fast_forward_speed>,
        .normalize_int = &NormalizeFastForwardSpeedValue,
    },
#endif
#if BOF3_FEATURE_CHEATS
    {
        .id = "cheats.no_random_encounters",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "no_random_encounters",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "No Random Encounters",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Disable random battles on the field and world map",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::no_random_encounters>,
        .set_bool = &SetCheatBool<&CheatSettings::no_random_encounters>,
    },
    {
        .id = "qol.fast_run",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "fast_run",
        .alias_id = "cheats.fast_run",
        .alias_section = "cheats",
        .alias_key = "fast_run",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Fast Run",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Double running speed on the field and world map",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::fast_run>,
        .set_bool = &SetCheatBool<&CheatSettings::fast_run>,
    },
#endif
#if BOF3_FEATURE_FAST_FORWARD
    {
        .id = "qol.fast_forward_mode",
        .type = SettingType::Choice,
        .section = "qol",
        .key = "fast_forward_mode",
        .alias_id = "gameplay.fast_forward_mode",
        .alias_section = "gameplay",
        .alias_key = "fast_forward_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast-Forward Mode",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fast-forward activation mode (hold or toggle)",
        .default_int = 0,
        .choices = kFastForwardModeChoices,
        .get_int = &GetFastForwardModeInt,
        .set_int = &SetFastForwardModeInt,
    },
    {
        .id = "qol.mute_fast_forward",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "mute_fast_forward",
        .alias_id = "gameplay.mute_fast_forward",
        .alias_section = "gameplay",
        .alias_key = "mute_fast_forward",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Mute on Fast-Forward",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Silence audio while fast-forwarding",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_fast_forward>,
        .set_bool = &SetBoolField<&Settings::mute_fast_forward>,
    },
#endif
#if BOF3_FEATURE_REWIND
    {
        .id = "gameplay.rewind_enabled",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "rewind_enabled",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Rewind History",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Record periodic snapshots for live rewind",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::rewind_enabled>,
        .set_bool = &SetBoolField<&Settings::rewind_enabled>,
    },
    {
        .id = "gameplay.rewind_memory_mb",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "rewind_memory_mb",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Rewind Memory",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help =
            "Limit stored rewind history. Lowering the limit removes the oldest snapshots first.",
        .default_int = kDefaultRewindMemoryMb,
        .int_min = kMinRewindMemoryMb,
        .int_max = kMaxRewindMemoryMb,
        .int_step = 8,
        .unit = "MiB",
        .get_int = &GetIntField<&Settings::rewind_memory_mb>,
        .set_int = &SetIntField<&Settings::rewind_memory_mb>,
    },
#endif
#if BOF3_FEATURE_CHEATS
    {
        .id = "cheats.exp_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "exp_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "EXP Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle experience point multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::exp_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::exp_multiplier>,
        .normalize_int = &NormalizeCheatMult,
    },
    {
        .id = "cheats.zenny_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "zenny_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Zenny Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle zenny reward multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::zenny_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::zenny_multiplier>,
        .normalize_int = &NormalizeCheatMult,
    },
    {
        .id = "cheats.drop_rate_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "drop_rate_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Drop Rate Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle item drop rate multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .normalize_int = &NormalizeCheatMult,
    },
    {
        .id = "cheats.item_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "item_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Item Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Multiplier applied to received item quantities",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::item_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::item_multiplier>,
        .normalize_int = &NormalizeCheatMult,
    },
    {
        .id = "cheats.fish_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "fish_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fish Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Multiplier applied to caught fish quantities (1x-10x)",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxFishMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::fish_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::fish_multiplier>,
    },
    {
        .id = "cheats.keep_fishing_lure",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "keep_fishing_lure",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Never Lose Fishing Lure",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep your equipped lure if the fishing line snaps",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::keep_fishing_lure>,
        .set_bool = &SetCheatBool<&CheatSettings::keep_fishing_lure>,
    },
    {
        .id = "cheats.second_wind",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "second_wind",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Second Wind",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Survivors recover full HP and AP the moment a battle is won",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::second_wind>,
        .set_bool = &SetCheatBool<&CheatSettings::second_wind>,
    },
    {
        .id = "cheats.shared_training",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "shared_training",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Shared Training",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Every surviving ally earns the full battle EXP instead of a split share",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::shared_training>,
        .set_bool = &SetCheatBool<&CheatSettings::shared_training>,
    },
    {
        .id = "cheats.master_learn_all",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "master_learn_all",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Master: Learn All at Once",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "A master teaches every skill a member qualifies for in one talk, one message each",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::master_learn_all>,
        .set_bool = &SetCheatBool<&CheatSettings::master_learn_all>,
    },
    {
        .id = "cheats.free_skill_notes",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "free_skill_notes",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Free Skill Notes",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Allow transferring skills in camp without spending Skill Ink",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::free_skill_notes>,
        .set_bool = &SetCheatBool<&CheatSettings::free_skill_notes>,
    },
    {
        .id = "cheats.encounter_rate",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "encounter_rate",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Encounter Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Random battle frequency in percent of retail",
        .default_int = 100,
        .int_min = 25,
        .int_max = 200,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::encounter_rate>,
        .set_int = &SetCheatValue<&CheatSettings::encounter_rate>,
    },
    {
        .id = "cheats.bench_exp_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "bench_exp_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Bench EXP",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Share of battle EXP that benched party members earn",
        .default_int = 0,
        .int_min = 0,
        .int_max = 100,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::bench_exp_percent>,
        .set_int = &SetCheatValue<&CheatSettings::bench_exp_percent>,
    },
    {
        .id = "cheats.level_lock",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "level_lock",
        .menu_page = SettingPage::None,
        .menu_tier = SettingTier::Advanced,
        .label = "Level Lock",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Per-character EXP lock bitmask (0 = none, 255 = all characters)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 255,
        .int_step = 1,
        .get_int = &GetCheatInt<&CheatSettings::level_lock>,
        .set_int = &SetCheatValue<&CheatSettings::level_lock>,
    },
    {
        .id = "cheats.learn_rate_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "learn_rate_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Skill Learn Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Chance to learn an enemy skill (retail, smooth pity, 2x, guaranteed)",
        .default_int = 0,
        .choices = kLearnRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::learn_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::learn_rate_mode>,
    },
    {
        .id = "cheats.steal_rate_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "steal_rate_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Steal Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Steal success (retail, pity per miss, 2x, 3x, guaranteed)",
        .default_int = 0,
        .choices = kStealRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::steal_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::steal_rate_mode>,
    },
    {
        .id = "cheats.escape_rate_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "escape_rate_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Escape Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Escape success (retail, 2x, guaranteed outside boss battles)",
        .default_int = 0,
        .choices = kEscapeRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::escape_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::escape_rate_mode>,
    },
    {
        .id = "cheats.master_penalty_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "master_penalty_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Master Penalties",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Negative master level-up modifiers (retail, half, none)",
        .default_int = 0,
        .choices = kMasterPenaltyChoices,
        .get_int = &GetCheatInt<&CheatSettings::master_penalty_mode>,
        .set_int = &SetCheatValue<&CheatSettings::master_penalty_mode>,
    },
    {
        .id = "cheats.master_level_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "master_level_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Master Lessons",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Levels needed per master lesson (retail, half, one)",
        .default_int = 0,
        .choices = kMasterLevelChoices,
        .get_int = &GetCheatInt<&CheatSettings::master_level_mode>,
        .set_int = &SetCheatValue<&CheatSettings::master_level_mode>,
    },
    {
        .id = "cheats.post_battle_recovery",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "post_battle_recovery",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Post-Battle Recovery",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "After a win: cleanse survivors, also revive at 1 HP, or restore full HP and AP",
        .default_int = 0,
        .choices = kRecoveryChoices,
        .get_int = &GetCheatInt<&CheatSettings::post_battle_recovery>,
        .set_int = &SetCheatValue<&CheatSettings::post_battle_recovery>,
    },
    {
        .id = "cheats.field_step_regen",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "field_step_regen",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Field Step Regen",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Recover HP while walking on the field (light, medium, strong)",
        .default_int = 0,
        .choices = kStepRegenChoices,
        .get_int = &GetCheatInt<&CheatSettings::field_step_regen>,
        .set_int = &SetCheatValue<&CheatSettings::field_step_regen>,
    },
    {
        .id = "cheats.ap_cost_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "ap_cost_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "AP Cost",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Ability AP cost in percent of retail",
        .default_int = 100,
        .int_min = 25,
        .int_max = 100,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::ap_cost_percent>,
        .set_int = &SetCheatValue<&CheatSettings::ap_cost_percent>,
    },
    {
        .id = "cheats.dragon_ap_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "dragon_ap_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Dragon AP Cost",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Dragon transformation AP cost in percent of retail",
        .default_int = 100,
        .int_min = 25,
        .int_max = 100,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::dragon_ap_percent>,
        .set_int = &SetCheatValue<&CheatSettings::dragon_ap_percent>,
    },
    {
        .id = "cheats.shop_buy_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "shop_buy_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Shop Prices",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shop buying price in percent of retail",
        .default_int = 100,
        .int_min = 25,
        .int_max = 100,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_buy_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_buy_percent>,
    },
    {
        .id = "cheats.shop_sell_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "shop_sell_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Sell Prices",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shop selling price in percent of retail",
        .default_int = 100,
        .int_min = 100,
        .int_max = 200,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_sell_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_sell_percent>,
    },
    {
        .id = "qol.fairy_speed",
        .type = SettingType::IntRange,
        .section = "qol",
        .key = "fairy_speed",
        .alias_id = "cheats.fairy_speed",
        .alias_section = "cheats",
        .alias_key = "fairy_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fairy Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fairy ticks per frame (1 is retail)",
        .default_int = 1,
        .int_min = 1,
        .int_max = 5,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::fairy_speed>,
        .set_int = &SetCheatValue<&CheatSettings::fairy_speed>,
    },
    {
        .id = "cheats.fishing_tension_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "fishing_tension_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fishing Line",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Line tension before it snaps (retail, forgiving, relaxed, no snap)",
        .default_int = 0,
        .choices = kFishingTensionChoices,
        .get_int = &GetCheatInt<&CheatSettings::fishing_tension_mode>,
        .set_int = &SetCheatValue<&CheatSettings::fishing_tension_mode>,
    },
    {
        .id = "cheats.desert_water_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "desert_water_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Desert Water",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Water drain in the desert (retail, half, none)",
        .default_int = 0,
        .choices = kDesertWaterChoices,
        .get_int = &GetCheatInt<&CheatSettings::desert_water_mode>,
        .set_int = &SetCheatValue<&CheatSettings::desert_water_mode>,
    },
    {
        .id = "qol.always_run",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "always_run",
        .alias_id = "cheats.always_run",
        .alias_section = "cheats",
        .alias_key = "always_run",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Always Run",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep the game's auto-run option switched on",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::always_run>,
        .set_bool = &SetCheatBool<&CheatSettings::always_run>,
    },
    {
        .id = "qol.always_sort",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "always_sort",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Always Sort",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep inventory and ability lists sorted in the last chosen order",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::always_sort>,
        .set_bool = &SetCheatBool<&CheatSettings::always_sort>,
    },
#endif
    {
        .id = "gameplay.suspend_on_quit",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "suspend_on_quit",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Suspend and Resume on Quit",
        .apply_mode = ApplyMode::OnQuit,
        .vanilla_off = true,
        .help = "Save a suspend state on exit and resume on next launch",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::suspend_on_quit>,
        .set_bool = &SetBoolField<&Settings::suspend_on_quit>,
    },
#if BOF3_FEATURE_CRASH_BACKUP
    {
        .id = "gameplay.crash_backup_minutes",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "crash_backup_minutes",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Crash Backup Interval",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Rolling crash-recovery backup interval in minutes (0 disables, default 0)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 60,
        .int_step = 1,
        .unit = "min",
        .get_int = &GetIntField<&Settings::crash_backup_minutes>,
        .set_int = &SetIntField<&Settings::crash_backup_minutes>,
    },
#endif
#if BOF3_FEATURE_FAST_CD_LOAD
    {
        .id = "qol.fast_cd_load",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "fast_cd_load",
        .alias_id = "gameplay.fast_cd_load",
        .alias_section = "gameplay",
        .alias_key = "fast_cd_load",
        .cli_flag = "--fast-cd-load",
        .cli_usage = "--fast-cd-load",
        .cli_group = "Settings",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast CD Loading",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Accelerate non-streaming CD loads within the game's sector buffer limit "
                "([qol] fast_cd_load)",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fast_cd_load>,
        .set_bool = &SetBoolField<&Settings::fast_cd_load>,
    },
#endif
#if BOF3_FEATURE_FAST_STORY
    {
        .id = "qol.fast_story",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "fast_story",
        .alias_id = "gameplay.fast_story",
        .alias_section = "gameplay",
        .alias_key = "fast_story",
        .cli_flag = "--fast-story",
        .cli_usage = "--fast-story",
        .cli_group = "Settings",
        .save_in_bulk = false,
        .help = "Set Message Speed to Instant",
        .set_bool = [](Settings& settings, bool enabled)
        { settings.message_speed = enabled ? kInstantMessageSpeed : 1; },
    },
    {
        .id = "qol.message_speed",
        .type = SettingType::Choice,
        .section = "qol",
        .key = "message_speed",
        .alias_id = "gameplay.message_speed",
        .alias_section = "gameplay",
        .alias_key = "message_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Message Speed",
        .vanilla_off = true,
        .help = "Dialogue reveal speed (1x uses the in-game setting, 2x, 4x, or instant)",
        .default_int = 1,
        .choices = kMessageSpeedChoices,
        .get_int = &GetIntField<&Settings::message_speed>,
        .set_int = &SetIntField<&Settings::message_speed>,
    },
#endif
    {
        .id = "qol.intro_fade",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "intro_fade",
        .alias_id = "gameplay.intro_fade",
        .alias_section = "gameplay",
        .alias_key = "intro_fade",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Intro Fade-In",
        .apply_mode = ApplyMode::Restart,
        .vanilla_off = true,
        .help = "Smoothly fade in the first frame on launch",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::intro_fade>,
        .set_bool = &SetBoolField<&Settings::intro_fade>,
    },
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    {
        .id = "qol.battle_fast_forward",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "battle_fast_forward",
        .alias_id = "gameplay.battle_fast_forward",
        .alias_section = "gameplay",
        .alias_key = "battle_fast_forward",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Battle Fast-Forward",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Speed up simulation automatically while in battle",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::battle_fast_forward>,
        .set_bool = &SetBoolField<&Settings::battle_fast_forward>,
    },
#endif
#if BOF3_FEATURE_SKIP_LOGO
    {
        .id = "qol.skip_logo",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "skip_logo",
        .alias_id = "gameplay.skip_logo",
        .alias_section = "gameplay",
        .alias_key = "skip_logo",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Skip Logo Movie",
        .apply_mode = ApplyMode::Restart,
        .vanilla_off = true,
        .help = "Skip the startup publisher logo movie",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::skip_logo>,
        .set_bool = &SetBoolField<&Settings::skip_logo>,
    },
#endif
    {
        .id = "qol.quick_title",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "quick_title",
        .alias_id = "gameplay.quick_title",
        .alias_section = "gameplay",
        .alias_key = "quick_title",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Faster Title Load",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shorten the loading pause after the logo without skipping the movie",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::quick_title>,
        .set_bool = &SetBoolField<&Settings::quick_title>,
    },
    {
        .id = "cheats.rng_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "rng_mode",
        .alias_id = "gameplay.rng_mode",
        .alias_section = "gameplay",
        .alias_key = "rng_mode",
        .cli_flag = "--rng-mode",
        .cli_usage = "--rng-mode MODE",
        .cli_group = "Settings",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Random Rolls",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Choose original rolls, a PCG mix, or a Xoshiro256++ mix of each roll",
        .default_int = 0,
        .choices = kRngChoices,
        .get_int = &GetRngModeField,
        .set_int = &SetRngModeField,
    },
    {
        .id = "fixes.fix_desert_notes",
        .type = SettingType::Bool,
        .section = "fixes",
        .key = "fix_desert_notes",
        .alias_id = "gameplay.fix_desert_notes",
        .alias_section = "gameplay",
        .alias_key = "fix_desert_notes",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Desert Directions",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Correct two wrong turns in the written desert route",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fix_desert_notes>,
        .set_bool = &SetBoolField<&Settings::fix_desert_notes>,
    },
    {
        .id = "fixes.fix_item_rollback",
        .type = SettingType::Bool,
        .section = "fixes",
        .key = "fix_item_rollback",
        .alias_id = "gameplay.fix_item_rollback",
        .alias_section = "gameplay",
        .alias_key = "fix_item_rollback",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Keep Unequipped Gear",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Preserve gear when cancelling a queued battle item after changing equipment",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fix_item_rollback>,
        .set_bool = &SetBoolField<&Settings::fix_item_rollback>,
    },
    {
        .id = "qol.title_settings_shortcut",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "title_settings_shortcut",
        .alias_id = "gameplay.title_settings_shortcut",
        .alias_section = "gameplay",
        .alias_key = "title_settings_shortcut",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Title Settings Shortcut",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Offer a shortcut to Enhanced settings on the title screen",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::title_settings_shortcut>,
        .set_bool = &SetBoolField<&Settings::title_settings_shortcut>,
    },
#if BOF3_FEATURE_AUTO_SAVE_AREA
    {
        .id = "gameplay.auto_save_area",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "auto_save_area",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Auto-Save on Area Change",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Automatically write an auto-save state when entering a new area",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::auto_save_area>,
        .set_bool = &SetBoolField<&Settings::auto_save_area>,
    },
#endif
    {
        .id = "gameplay.developer_mode",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "developer_mode",
        .cli_flag = "--dev",
        .cli_usage = "--dev",
        .cli_group = "Developer",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Developer Mode",
        .apply_mode = ApplyMode::Immediate,
        .help = "Reveal the Developer tab and enable the debug console",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::developer_mode>,
        .set_bool = &SetBoolField<&Settings::developer_mode>,
    },
    {
        .id = "gameplay.glyph_style",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "glyph_style",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Button Icons",
        .apply_mode = ApplyMode::Immediate,
        .help = "Button icons in prompts. Auto matches the connected controller.",
        .default_int = 0,
        .choices = kGlyphStyleChoices,
        .get_int = &GetIntField<&Settings::glyph_style>,
        .set_int = &SetIntField<&Settings::glyph_style>,
    },
    {
        .id = "gameplay.vibration_strength",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "vibration_strength",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Controller Vibration",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Vibrate when the party loses HP in battle (0 disables)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 100,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::vibration_strength>,
        .set_int = &SetIntField<&Settings::vibration_strength>,
    },
#if BOF3_FEATURE_CHEATS
    {
        .id = "gameplay.turbo_confirm",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "turbo_confirm",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Turbo Confirm",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Rapid-fire confirm button while held",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::turbo_confirm>,
        .set_bool = &SetBoolField<&Settings::turbo_confirm>,
    },
#endif
    {
        .id = "saves.card1",
        .type = SettingType::String,
        .section = "saves",
        .key = "card1",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Memory card image file name for Slot 1",
        .default_string = "card1.mcr",
        .get_string = &GetStrField<&Settings::memcard_slot1>,
        .set_string = &SetStrField<&Settings::memcard_slot1>,
    },
    {
        .id = "saves.card2",
        .type = SettingType::String,
        .section = "saves",
        .key = "card2",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Memory card image file name for Slot 2",
        .default_string = "card2.mcr",
        .get_string = &GetStrField<&Settings::memcard_slot2>,
        .set_string = &SetStrField<&Settings::memcard_slot2>,
    },
    {
        .id = "radial.slot_1",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_1",
        .menu_page = SettingPage::None,
        .label = "Radial North (1)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 1 (North)",
        .default_string = "save",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<0>,
        .set_string = &SetRadialSlot<0>,
    },
    {
        .id = "radial.slot_2",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_2",
        .menu_page = SettingPage::None,
        .label = "Radial North-East (2)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 2 (North-East)",
        .default_string = "load",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<1>,
        .set_string = &SetRadialSlot<1>,
    },
    {
        .id = "radial.slot_3",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_3",
        .menu_page = SettingPage::None,
        .label = "Radial South-East (3)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 3 (South-East)",
#if BOF3_FEATURE_REWIND
        .default_string = "rewind",
#else
        .default_string = "screenshot",
#endif
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<2>,
        .set_string = &SetRadialSlot<2>,
    },
    {
        .id = "radial.slot_4",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_4",
        .menu_page = SettingPage::None,
        .label = "Radial South (4)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 4 (South)",
        .default_string = "fast_forward",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<3>,
        .set_string = &SetRadialSlot<3>,
    },
    {
        .id = "radial.slot_5",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_5",
        .menu_page = SettingPage::None,
        .label = "Radial South-West (5)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 5 (South-West)",
        .default_string = "fast_story",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<4>,
        .set_string = &SetRadialSlot<4>,
    },
    {
        .id = "radial.slot_6",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_6",
        .menu_page = SettingPage::None,
        .label = "Radial North-West (6)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 6 (North-West)",
        .default_string = "menu",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<5>,
        .set_string = &SetRadialSlot<5>,
    },
});

struct DynamicProviderSlot
{
    std::string_view id;
    DynamicChoicesProvider provider = nullptr;
};

constexpr std::size_t kMaxDynamicProviders = 16U;
std::array<DynamicProviderSlot, kMaxDynamicProviders> s_dynamic_providers{};
std::size_t s_dynamic_provider_count = 0U;

}

std::span<const SettingSpec> SettingsTable() noexcept
{
    return kSettingsTable;
}

namespace
{
template <typename Pred> const SettingSpec* FindSpec(Pred pred) noexcept
{
    const auto it = std::ranges::find_if(kSettingsTable, pred);
    return it == kSettingsTable.end() ? nullptr : &*it;
}
} // namespace

const SettingSpec* FindSetting(std::string_view id) noexcept
{
    if (const SettingSpec* exact = FindSpec([id](const SettingSpec& s) { return s.id == id; }))
    {
        return exact;
    }
    return FindSpec([id](const SettingSpec& s) { return !s.alias_id.empty() && s.alias_id == id; });
}

const SettingSpec* FindSettingByKey(std::string_view section, std::string_view key) noexcept
{
    if (const SettingSpec* exact = FindSpec([section, key](const SettingSpec& s)
                                            { return s.section == section && s.key == key; }))
    {
        return exact;
    }
    return FindSpec(
        [section, key](const SettingSpec& s)
        { return !s.alias_section.empty() && s.alias_section == section && s.alias_key == key; });
}

const SettingSpec* FindSettingByCliFlag(std::string_view cli_flag) noexcept
{
    return cli_flag.empty()
               ? nullptr
               : FindSpec([cli_flag](const SettingSpec& s) { return s.cli_flag == cli_flag; });
}

namespace
{
void ResetVanillaSetting(const SettingSpec& spec, Settings& settings) noexcept
{
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        spec.set_bool(settings, false);
    }
    else if ((spec.type == SettingType::IntRange || spec.type == SettingType::Choice) &&
             spec.set_int != nullptr)
    {
        const int off_val =
            (spec.type == SettingType::IntRange && spec.int_min == 0) ? 0 : spec.default_int;
        spec.set_int(settings, off_val);
    }
    else if (spec.type == SettingType::FloatRange && spec.set_float != nullptr)
    {
        spec.set_float(settings, spec.default_float);
    }
    else if (spec.type == SettingType::String && spec.set_string != nullptr)
    {
        spec.set_string(settings, spec.default_string);
    }
}
}

namespace
{
bool MatchesLookPreset(const Settings& s, const LookPresetSpec& p) noexcept
{
    const bool want_precise = p.precise_geometry.value_or(p.preset != LookPreset::Faithful);
    const bool timing_ok =
        s.precise_geometry == want_precise &&
        p.motion_interpolation.value_or(s.motion_interpolation) == s.motion_interpolation &&
        p.vsync_mode.value_or(s.vsync_mode) == s.vsync_mode &&
        p.rewind_enabled.value_or(s.rewind_enabled) == s.rewind_enabled;
    const bool scale_ok = s.texture_policy == p.texture_policy &&
                          s.texture_scale == p.texture_scale &&
                          (p.texture_scale == 0 || s.texture_scale_algo == p.texture_scale_algo);
    const bool aspect_ok = p.aspect_mode.value_or(s.aspect_mode) == s.aspect_mode &&
                           p.widescreen_mode.value_or(s.widescreen_mode) == s.widescreen_mode;
    const bool render_ok =
        s.internal_res == p.internal_res && aspect_ok && s.aa_mode == p.aa_mode && scale_ok;
    const bool sampling_ok =
        s.tex_3d_filter == p.tex_3d_filter && s.present_shader == p.present_shader;
    const bool effects_ok =
        s.post_aa_mode == p.post_aa_mode && s.display_effect == p.display_effect;
    const bool color_ok = s.dither_mode == p.dither_mode && s.color_24bit == p.color_24bit;
    return timing_ok && render_ok && sampling_ok && effects_ok && color_ok &&
           s.chroma_smooth == p.chroma_smooth && s.linear_filter == p.linear_filter;
}
}

void ApplyLookPreset(Settings& settings, int preset) noexcept
{
    const std::span presets(kLookPresets);
    const auto it =
        std::ranges::find(presets, static_cast<LookPreset>(preset), &LookPresetSpec::preset);
    if (it == presets.end())
    {
        return;
    }
    const LookPresetSpec& p = *it;
    settings.internal_res = p.internal_res;
    settings.aspect_mode = p.aspect_mode.value_or(settings.aspect_mode);
    settings.widescreen_mode = p.widescreen_mode.value_or(settings.widescreen_mode);
    settings.aa_mode = p.aa_mode;
    settings.texture_policy = p.texture_policy;
    settings.precise_geometry = p.precise_geometry.value_or(p.preset != LookPreset::Faithful);
    settings.motion_interpolation = p.motion_interpolation.value_or(settings.motion_interpolation);
    settings.vsync_mode = p.vsync_mode.value_or(settings.vsync_mode);
    settings.rewind_enabled = p.rewind_enabled.value_or(settings.rewind_enabled);
    settings.texture_scale = p.texture_scale;
    settings.texture_scale_algo = p.texture_scale_algo;
    settings.tex_3d_filter = p.tex_3d_filter;
    settings.present_shader = p.present_shader;
    settings.post_aa_mode = p.post_aa_mode;
    settings.display_effect = p.display_effect;
    settings.dither_mode = p.dither_mode;
    settings.color_24bit = p.color_24bit;
    settings.chroma_smooth = p.chroma_smooth;
    settings.linear_filter = p.linear_filter;
}

bool ShouldPreferPerformancePreset(const HardwareProfile& hw) noexcept
{
    constexpr int kLowEndCpuCutoff = 2;
    constexpr int kLowEndRamMib = 4096;
    if (hw.software_renderer)
    {
        return true;
    }
    if (hw.logical_cpus > 0 && hw.logical_cpus <= kLowEndCpuCutoff)
    {
        return true;
    }
    return hw.system_ram_mib > 0 && hw.system_ram_mib <= kLowEndRamMib;
}

int RecommendedRewindMemoryMb(int system_ram_mib) noexcept
{
    constexpr int kLowRamMib = 4096;
    constexpr int kMidRamMib = 8192;
    constexpr int kLowRewindMb = 8;
    constexpr int kMidRewindMb = 16;
    if (system_ram_mib <= 0)
    {
        return kDefaultRewindMemoryMb;
    }
    if (system_ram_mib <= kLowRamMib)
    {
        return kLowRewindMb;
    }
    if (system_ram_mib <= kMidRamMib)
    {
        return kMidRewindMb;
    }
    return kDefaultRewindMemoryMb;
}

std::uint64_t RecommendedTextureScaleCacheBudgetBytes(int system_ram_mib) noexcept
{
    constexpr int kVeryLowRamMib = 2048;
    constexpr int kLowRamMib = 4096;
    constexpr int kMidRamMib = 8192;
    constexpr std::uint64_t kBytesPerMiB = 1024ULL * 1024ULL;
    constexpr std::uint64_t kTinyCacheMiB = 8ULL;
    constexpr std::uint64_t kLowCacheMiB = 16ULL;
    constexpr std::uint64_t kMidCacheMiB = 32ULL;
    constexpr std::uint64_t kDefaultCacheMiB = 64ULL;
    if (system_ram_mib <= 0)
    {
        return kDefaultCacheMiB * kBytesPerMiB;
    }
    if (system_ram_mib <= kVeryLowRamMib)
    {
        return kTinyCacheMiB * kBytesPerMiB;
    }
    if (system_ram_mib <= kLowRamMib)
    {
        return kLowCacheMiB * kBytesPerMiB;
    }
    if (system_ram_mib <= kMidRamMib)
    {
        return kMidCacheMiB * kBytesPerMiB;
    }
    return kDefaultCacheMiB * kBytesPerMiB;
}

void ApplyHardwareDefaultSettings(Settings& settings, const HardwareProfile& hw) noexcept
{
    settings.rewind_memory_mb = RecommendedRewindMemoryMb(hw.system_ram_mib);
    if (ShouldPreferPerformancePreset(hw))
    {
        ApplyLookPreset(settings, static_cast<int>(LookPreset::Performance));
    }
    else if (hw.steam_deck)
    {
        ApplyLookPreset(settings, static_cast<int>(LookPreset::SteamDeck));
    }
}

int DetectLookPreset(const Settings& settings) noexcept
{
    for (const LookPresetSpec& preset : kLookPresets)
    {
        if (MatchesLookPreset(settings, preset))
        {
            return static_cast<int>(preset.preset);
        }
    }
    return static_cast<int>(LookPreset::Custom);
}

void ApplyVanillaSettings(Settings& settings) noexcept
{
    constexpr int kVanillaAspectConsolePar = 4;
    for (const SettingSpec& spec : kSettingsTable)
    {
        if (spec.vanilla_off)
        {
            ResetVanillaSetting(spec, settings);
        }
    }
    settings.internal_res = 1U;
    settings.aspect_mode = kVanillaAspectConsolePar;
    settings.widescreen_mode = 0;
}

int ChoiceIndexForValue(const SettingSpec& spec, int value) noexcept
{
    const auto it =
        std::ranges::find_if(spec.choices, [value](const auto& c) { return c.value == value; });
    return it == spec.choices.end() ? 0 : static_cast<int>(it - spec.choices.begin());
}

int ChoiceValueForIndex(const SettingSpec& spec, int index) noexcept
{
    if (spec.choices.empty())
    {
        return spec.default_int;
    }
    const auto idx = (index >= 0 && static_cast<std::size_t>(index) < spec.choices.size())
                         ? static_cast<std::size_t>(index)
                         : 0U;
    return spec.choices[idx].value;
}

std::string_view ChoiceConfigName(const SettingSpec& spec, int value) noexcept
{
    if (spec.choices.empty())
    {
        return {};
    }
    const int idx = ChoiceIndexForValue(spec, value);
    return spec.choices[static_cast<std::size_t>(idx)].config_name;
}

namespace
{
std::string FormatSettingDefault(const SettingSpec& spec)
{
    switch (spec.type)
    {
    case SettingType::Bool:
        return spec.default_bool ? "true" : "false";
    case SettingType::Choice:
        return spec.config_as_int ? std::to_string(spec.default_int)
                                  : std::format("\"{}\"", ChoiceConfigName(spec, spec.default_int));
    case SettingType::IntRange:
        return std::to_string(spec.default_int);
    case SettingType::FloatRange:
        return std::format("{:.1f}", spec.default_float);
    case SettingType::String:
    case SettingType::Path:
        return std::format("\"{}\"", spec.default_string);
    }
    return {};
}
}

void RegisterDynamicChoices(std::string_view setting_id, DynamicChoicesProvider provider) noexcept
{
    for (std::size_t i = 0U; i < s_dynamic_provider_count; ++i)
    {
        if (s_dynamic_providers[i].id == setting_id)
        {
            s_dynamic_providers[i].provider = provider;
            return;
        }
    }
    if (s_dynamic_provider_count < kMaxDynamicProviders)
    {
        s_dynamic_providers[s_dynamic_provider_count++] = {.id = setting_id, .provider = provider};
    }
}

std::vector<DynamicChoice> ResolveDynamicChoices(const SettingSpec& spec)
{
    for (std::size_t i = 0U; i < s_dynamic_provider_count; ++i)
    {
        if (s_dynamic_providers[i].id == spec.id && s_dynamic_providers[i].provider != nullptr)
        {
            return s_dynamic_providers[i].provider();
        }
    }
    return {};
}

std::string FormatSettingsTomlMarkdown()
{
    std::vector<std::string_view> sections;
    for (const SettingSpec& spec : kSettingsTable)
    {
        if (std::ranges::find(sections, spec.section) == sections.end())
        {
            sections.push_back(spec.section);
        }
    }
    std::string out = "```toml\n";
    bool first_section = true;
    for (const std::string_view section : sections)
    {
        if (!first_section)
        {
            out += '\n';
        }
        first_section = false;
        out += std::format("[{}]\n", section);
        for (const SettingSpec& spec : kSettingsTable)
        {
            if (spec.section == section && spec.id != "qol.fast_story")
            {
                out +=
                    std::format("{} = {}  # {}\n", spec.key, FormatSettingDefault(spec), spec.help);
            }
        }
    }
    out += "```";
    return out;
}

}
