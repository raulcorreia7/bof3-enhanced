#pragma once

#include "console/spu/audio.h"

#include "api/runtime/gameplay.h"
#include "base/clock.h"
#include "engine/settings/paths.h"
#include "engine/settings/video_settings.h"
#include "features/cheats/cheat_settings.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
struct Game;
class PackSet;
struct SettingSpec;

inline constexpr unsigned kMaxInternalResSetting = 8U;
inline constexpr unsigned kAutoInternalRes = 0U;
inline constexpr unsigned kInternalRes1x = 1U;
inline constexpr unsigned kInternalRes2x = 2U;
inline constexpr unsigned kInternalRes4x = 4U;
inline constexpr int kDefaultHUDOpacity = 45;
inline constexpr unsigned kUncappedFastForwardSpeed = 0U;
inline constexpr unsigned kDefaultFastForwardSpeed = 4U;
inline constexpr unsigned kMinFastForwardSpeed = 1U;
inline constexpr unsigned kMaxFastForwardSpeed = 100U;
inline constexpr unsigned kMaxFastForwardPreset = 32U;
inline constexpr int kInstantMessageSpeed = 0;
inline constexpr int kMaxMessageSpeed = 64;
inline constexpr int kDefaultHangTimeoutSec = 20;
inline constexpr int kDefaultRewindMemoryMb = 32;
inline constexpr int kMinRewindMemoryMb = 0;
inline constexpr int kMaxRewindMemoryMb = 4096;
inline constexpr int kMinRewindMemoryUiMb = 8;
inline constexpr int kMaxRewindMemoryUiMb = 256;
inline constexpr int kMinCrashBackupMinutes = 0;
inline constexpr int kMaxCrashBackupMinutes = 1440;
inline constexpr int kMaxCrashBackupUiMinutes = 60;
inline constexpr int kFrameLimitFollowVsync = core::kFrameLimitFollowVsync;
inline constexpr int kFrameLimitAdaptive = core::kFrameLimitAdaptive;
inline constexpr int kFrameLimitUnlimited = core::kFrameLimitUnlimited;
inline constexpr int kMinExplicitFrameLimitFps = core::kMinExplicitFrameLimitFps;
inline constexpr int kMaxExplicitFrameLimitFps = core::kMaxExplicitFrameLimitFps;
inline constexpr int kSettingsSchemaVersion = 1;
inline constexpr std::array<int, runtime::kMaxSortLists> kDefaultSortOrders = []() constexpr
{
    std::array<int, runtime::kMaxSortLists> values{};
    values.fill(runtime::kSortOrderNone);
    return values;
}();

enum class OpeningTier : std::uint16_t
{
    Auto = 0,
    Native = 1,
    Small = 720,
    Hd = 1080,
    Qhd = 1440,
};

struct ShotPresentSize
{
    int width = 0;
    int height = 0;
};

struct Options
{
    OpeningTier opening_tier = OpeningTier::Auto;
    bool opening_tier_given = false;
    std::filesystem::path disc;
    std::filesystem::path config;
    std::vector<std::filesystem::path> packs;
    std::shared_ptr<const PackSet> pack_files;
    std::optional<std::string> packed_config;
    std::filesystem::path asset_pack;
    std::filesystem::path texture_dump;
    std::filesystem::path log_file;
    std::string log_level{};
    std::string log_channels{};
    int verbosity = 0;
    bool help = false;
    bool help_all = false;
    bool version = false;
    bool build_info = false;
    bool doctor = false;
    bool check_update = false;
    bool update_on_next_launch = false;
    bool force_update = false;
    std::string update_channel;
    bool load_only = false;
    bool list_missing = false;
    std::string save_cmd;
    std::filesystem::path save_mcr;
    std::filesystem::path save_io;
    int save_slot = 0;
    std::string save_format;
    std::vector<core::VBlankAnchor> dump_at;
    std::string dump_path;
    unsigned internal_res = 0;
    bool internal_res_given = false;
    std::uint32_t soak_seed = 0;
    std::filesystem::path mods_dir;
    bool watch_mods = false;
    bool allow_native_mods = false;
    bool unrestricted_mods = false;
    std::filesystem::path game_module;
    std::vector<std::string> mod_ids;
    std::vector<std::string> mod_sources;
    bool plugin = false;
    std::uint32_t victory_seed = 0;
    std::filesystem::path input_script;

    bool headless = false;
    bool offscreen = false;
    bool mute_audio = false;
    bool unthrottled = false;
    bool fast_cd_load = false;
    bool vanilla = false;
    bool dev_mode = false;
    unsigned turbo = 0;
    std::string ui_open;
    std::string open_menu;
    std::string renderer;
    std::int64_t frames = 0;
    std::string until_image;
    std::vector<core::VBlankAnchor> shots;
    std::optional<ShotPresentSize> shot_present;
    bool vram_dump = false;
    std::filesystem::path out_dir;
    std::filesystem::path report;
    std::filesystem::path export_text;
    std::filesystem::path audio_out;
    std::filesystem::path spu_log;
    std::filesystem::path digest_log;
    std::filesystem::path crash_dir;
    std::filesystem::path decode_crash;
    std::filesystem::path record_input;
    std::filesystem::path load_snapshot;
    std::filesystem::path save_snapshot;
    std::filesystem::path sim_setup;
    int hang_timeout = kDefaultHangTimeoutSec;
    std::optional<bool> fullscreen_override;
    std::vector<std::string> set_overrides;
    std::string parse_error;
};

[[nodiscard]] std::optional<bool> ParseBoolText(std::string_view text);

std::string HelpText(bool all, const runtime::Game& game, std::string_view command = {});

Options ParseOptions(int argc, char** argv);

#ifdef ENHANCED_PK4
using PackLoaderFn = void (*)(Options&);
void SetPackLoader(PackLoaderFn fn) noexcept;
void RegisterPackLoader() noexcept;
void LoadPacks(Options& options);
#endif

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
inline constexpr int kFastForwardAudioTimeStretch =
    static_cast<int>(psx::FastForwardAudioMode::TimeStretch);
inline constexpr int kFastForwardAudioPitchShift =
    static_cast<int>(psx::FastForwardAudioMode::PitchShift);
inline constexpr int kFastForwardAudioMute = static_cast<int>(psx::FastForwardAudioMode::Mute);
inline constexpr int kDefaultLightIntensity = 65;
inline constexpr int kDefaultLightReach = 80;
inline constexpr int kDefaultShadowStrength = 80;
inline constexpr std::size_t kGlowColorCount = 4UZ;
inline constexpr std::size_t kRadialSlotCount = 6UZ;

struct Settings
{
    std::filesystem::path disc;
    unsigned internal_res = kDefaultInternalRes;
    unsigned window_width = 0;
    unsigned window_height = 0;
    std::string log_level{};
    std::string log_channels{};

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
    bool flash_reduction = false;
    int vsync_mode = platform::kVsyncOff;
    int frame_limit = core::kFrameLimitFps90;
    bool decoupled_render = true;
    int metrics_hud_mode = kMetricsHUDOff;
    bool debug_vram = false;
    bool debug_noclip = false;
    int hud_opacity = kDefaultHUDOpacity;
    int hud_corner = 0;
    int ui_font =
        0; // 0 = game (disc + BOF3 pixel), 1 = pixel (BOF3), 2 = modern (Inter), 3 = game_hq
    bool precise_geometry = true;
    int motion_interpolation = static_cast<int>(platform::MotionInterpolationMode::Standard);

    float volume = 1.0F;
    float music_volume = 1.0F;
    float sfx_volume = 1.0F;
    int audio_latency_mode = 1;
    bool audio_low_pass = false;
    int audio_character = 0;
    int audio_voice_interpolation = 0;
    int audio_mix_quality = 0;
    float audio_stereo_width = 1.0F;
    bool muted = false;
    bool mute_output = false;
    bool mute_on_focus_loss = false;
    bool pause_on_focus_loss = true;
    std::string audio_device{};

    unsigned fast_forward_speed = kDefaultFastForwardSpeed;
    bool fast_forward_toggle = false;
    bool battle_fast_forward = false;
    int fast_forward_audio = kFastForwardAudioTimeStretch;
    bool rewind_enabled = false;
    int rewind_memory_mb = kDefaultRewindMemoryMb;
    int glyph_style = 0;
    int vibration_strength = 0;
    bool vibration_combat = true;
    bool vibration_field = true;
    bool vibration_ui = true;
    int screen_shake = 0;
    bool feedback_audio_ducking = false;
    bool turbo_confirm = false;
    int touch_opacity = 65;
    int touch_scale = 100;
    int touch_layout = 1;
    int touch_stick_mode = 0;
    bool touch_haptics = true;
    bool touch_auto_dim = true;
    bool input_display = false;
    bool info_panel = false;
    bool master_alert = false;
    bool suspend_on_quit = false;
    bool auto_save_area = false;
    bool skip_logo = false;
    int opening_movie_tier = 0;
    bool title_settings_shortcut = true;
    int crash_backup_minutes = 0;
    bool fast_cd_load = false;
    bool loading_turbo = false;
    bool asset_cache = true;
    bool async_texture_decode = true;
    bool async_rewind = true;
    int message_speed = 1;
    bool quick_title = true;
    bool fix_desert_notes = false;
    runtime::RngMode rng_mode = runtime::RngMode::Original;
    bool fix_item_rollback = false;
    bool intro_fade = false;
    bool developer_mode = false;
    bool achievements_enabled = false;
    bool achievements_hardcore = false;
    bool achievements_notifications = true;
    std::string achievements_username{};
    bool update_check_automatically = true;
    std::string update_skip_version{};
    std::string update_channel = "stable";
    std::string update_target = "auto";
    std::string update_repository = "raulcorreia7/bof3-enhanced";
    std::string update_feed_url{};
    std::string update_download_base{};
    bool update_allow_custom_source = false;
    bool update_prompt_enabled = true;
    bool update_auto_apply = false;
    bool update_show_changelog = true;
    int update_prompt_timeout_seconds = 10;
    int update_check_frequency_hours = 0;
    bool content_enabled = true;
    bool content_auto_update = false;
    bool content_allow_custom_source = false;
    std::string content_manifest_url{};
    std::string content_manifest_file{};
    bool allow_native_mods = false;
    std::vector<std::string> mod_catalog_urls{};
    std::string memcard_slot1 = "card1.mcr";
    std::string memcard_slot2 = "card2.mcr";
#if defined(ENHANCED_SAVE_STATES) && ENHANCED_SAVE_STATES
    std::array<std::string, kRadialSlotCount> radial_slots = {
        "save", "load", "rewind", "fast_forward", "fast_story", "menu",
    };
#else
    std::array<std::string, kRadialSlotCount> radial_slots = {
        "card_save", "screenshot", "pause", "fast_forward", "fast_story", "menu",
    };
#endif
    CheatSettings cheats{};
    std::array<int, runtime::kMaxSortLists> sort_orders = kDefaultSortOrders;
};

Settings ReadSettings(const std::filesystem::path& file);
Settings ReadLaunchSettings(const Options& options, const std::filesystem::path& file);

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc);

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height);

bool SaveSortOrders(const std::filesystem::path& file, std::span<const int> orders);

struct LaunchOverrides
{
    Settings file;
    Settings launch;
};

bool SaveSettings(const std::filesystem::path& file, const Settings& settings,
                  const LaunchOverrides* overrides = nullptr);

bool UpdateConfigSection(const std::filesystem::path& file, std::string_view section,
                         std::string_view section_toml);

int MatchSettingChoiceToken(const SettingSpec& spec, std::string_view text);
int MatchSettingChoiceIntValue(const SettingSpec& spec, std::int64_t raw);

bool ApplySettingAssignment(Settings& settings, std::string_view assignment,
                            std::string* error_out = nullptr);

bool ApplyCliSettingOverrides(const Options& options, Settings& settings,
                              std::string* error_out = nullptr);

[[nodiscard]] std::filesystem::path ResolveConfigPath(const Options& options,
                                                      const std::filesystem::path& settings_dir,
                                                      std::string_view config_name);

unsigned EffectiveInternalRes(const Options& options, const Settings& settings);

[[nodiscard]] bool EffectiveFastCdLoad(const Options& options, const Settings& settings) noexcept;

std::vector<std::filesystem::path> DiscCandidates(const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir);

}
