#pragma once

#include "base/clock.h"
#include "platform/video/video.h"

#include <array>
#include <cstddef>

namespace runtime
{

inline constexpr unsigned kMaxInternalResSetting = 8U;
inline constexpr unsigned kAutoInternalRes = 0U;
inline constexpr unsigned kInternalRes1x = 1U;
inline constexpr unsigned kInternalRes2x = 2U;
inline constexpr unsigned kInternalRes4x = 4U;
inline constexpr int kFrameLimitFollowVsync = core::kFrameLimitFollowVsync;
inline constexpr int kFrameLimitAdaptive = core::kFrameLimitAdaptive;
inline constexpr int kFrameLimitUnlimited = core::kFrameLimitUnlimited;
inline constexpr int kMinExplicitFrameLimitFps = core::kMinExplicitFrameLimitFps;
inline constexpr int kMaxExplicitFrameLimitFps = core::kMaxExplicitFrameLimitFps;

enum class WidescreenMode : int
{
    Off = 0,
    Aspect16x10 = 1,
    Aspect16x9 = 2,
    Aspect21x9 = 3,
    Auto = 4,
    Aspect18x9 = 5,
    Aspect32x10 = 6,
    Aspect32x9 = 7,
};

inline constexpr int kDefaultAspectMode = static_cast<int>(platform::AspectMode::ConsolePar);
inline constexpr int kDefaultWidescreenMode = static_cast<int>(WidescreenMode::Auto);
inline constexpr int kDefaultTexturePolicy = static_cast<int>(platform::TexturePolicy::All);
inline constexpr unsigned kDefaultInternalRes = kInternalRes4x;
inline constexpr int kDefaultPixelArtSmoothing = 2;
inline constexpr int kDefaultLightIntensity = 65;
inline constexpr int kDefaultLightReach = 80;
inline constexpr int kDefaultShadowStrength = 80;
inline constexpr std::size_t kGlowColorCount = 4UZ;

struct VideoSettings
{
    unsigned internal_res = kDefaultInternalRes;
    unsigned window_width = 0;
    unsigned window_height = 0;
    bool fullscreen = true;
    int aspect_mode = static_cast<int>(platform::AspectMode::FourThree);
    int widescreen_mode = kDefaultWidescreenMode;
    bool linear_filter = false;
    int present_shader = static_cast<int>(platform::OutputFilter::PixelArtAA);
    int tex_3d_filter = static_cast<int>(platform::TextureFilter::PixelArtAA);
    int pixel_art_smoothing = kDefaultPixelArtSmoothing;
    int battle_occlusion_reveal = static_cast<int>(platform::BattleOcclusionMode::Translucent);
    int texture_scale = static_cast<int>(platform::TextureScale::Scale4x);
    int texture_policy = static_cast<int>(platform::TexturePolicy::Smart);
    int aa_mode = static_cast<int>(platform::AntiAliasMode::Msaa2x);
    int dither_mode = static_cast<int>(platform::DitherMode::Deband);
    bool color_24bit = true;
    bool chroma_smooth = true;
    int hdr_mode = 0; // 0=off, 1=auto, 2=on
    int hdr_peak_nits = 1000;
    int hdr_paper_white_nits = 200;
    int tonemap_mode = 0; // 0=none, 1=reinhard, 2=aces, 3=agx, 4=khronos_pbr_neutral
    int post_aa_mode = static_cast<int>(platform::PostAaMode::Cmaa2);
    int display_effect = static_cast<int>(platform::DisplayEffect::None);
    int cas_sharpness = 0;
    int radiance_cascades = 0;
    bool radiance_all_lighting = false;
    int soft_shadows = 0;
    int light_intensity = kDefaultLightIntensity;
    int light_reach = kDefaultLightReach;
    int shadow_strength = kDefaultShadowStrength;
    int ambient_occlusion = 0;
    int rim_lighting = 0;
    int light_shafts = 0;
    int bloom = 0;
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
    int ambient_particles = 0;
    bool environment_light = false;
    bool area_atmospheres = false;
    int water_effects = 0;
    int footstep_particles = 0;
    int day_night_cycle = 0;
    int weather = 0;
    int color_grade = 0;
    int mist = 0;
    int depth_fog = 0;
    int scene_detail = 0;
    int surface_sheen = 0;
    int depth_of_field = 0;
    std::array<int, kGlowColorCount> glow_colors = {-1, -1, -1, -1};
    int vsync_mode = platform::kVsyncOff;
    int frame_limit = core::kFrameLimitFps90;
    bool decoupled_render = true;
    bool precise_geometry = true;
    int motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Standard);
};

} // namespace runtime
